// The pipelines of the native draw (task T-0041). pipelines.h says what is made and where the rules come from.
#include "pipelines.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <filesystem>

#include "../../backend/pool.h"
#include "../../backend/recipe.h"
#include "../../backend/thread_cycles.h"
#include "../../shaders/matched.h"
#include "../../../platform/core/quiet_thread.h"
#include "../../sync/src/thread_name.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__linux__)
#include <pthread.h>
#include <sched.h>
#include <time.h>
#endif

namespace bf::render::draw {

namespace {

constexpr VkShaderStageFlags kGuestStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
#ifndef _WIN32
constexpr int kWorkersBack = 5;  // steps below the game's threads (quiet_thread.h)
#endif

uint64_t mix(uint64_t h) {
  h ^= h >> 33;
  h *= 0xFF51AFD7ED558CCDull;
  h ^= h >> 33;
  h *= 0xC4CEB9FE1A85EC53ull;
  h ^= h >> 33;
  return h;
}

}  // namespace

uint32_t compile_thread_limit(const ThreadFacts& facts) {
  const uint32_t hardware = std::max(1u, facts.hardware);
  const uint64_t kept = 1ull << 30, each = 512ull << 20;
  if (facts.available_memory == 0) return hardware;
  const uint64_t by_memory = facts.available_memory > kept ? (facts.available_memory - kept) / each : 0;
  return uint32_t(std::clamp<uint64_t>(by_memory, 1, hardware));
}

uint32_t compile_threads(int32_t wanted, int32_t apu_cap, const ThreadFacts& facts) {
  const uint32_t limit = compile_thread_limit(facts);
  // Its smallest number is 4, whatever the processors. Ours is never more than they are: on two of them four threads only
  // held more memory and took turns.
  const uint32_t least = std::clamp(facts.processors, 1u, 4u);
  uint32_t threads = wanted > 0   ? uint32_t(wanted)
                     : wanted < 0 ? limit
                                  : std::clamp(facts.processors > 2 ? facts.processors - 2 : least, least, 16u);
  if (wanted == 0 && apu_cap > 0 && uint32_t(apu_cap) < threads && facts.integrated_gpu && facts.battery) {
    threads = uint32_t(apu_cap);
  }
  return std::min(threads, limit);
}

ThreadFacts this_machine(const backend::Device& device) {
  ThreadFacts facts;
  facts.hardware = std::max(1u, std::thread::hardware_concurrency());
  facts.processors = facts.hardware;
  facts.integrated_gpu = device.properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
#ifdef _WIN32
  DWORD_PTR process = 0, system = 0;
  if (GetProcessAffinityMask(GetCurrentProcess(), &process, &system) && process) {
    uint32_t count = 0;
    for (DWORD_PTR m = process; m; m &= m - 1) ++count;
    facts.processors = count;
  }
  MEMORYSTATUSEX memory{};
  memory.dwLength = sizeof(memory);
  if (GlobalMemoryStatusEx(&memory)) facts.available_memory = memory.ullAvailPhys;
  SYSTEM_POWER_STATUS power{};
  facts.battery = GetSystemPowerStatus(&power) && power.BatteryFlag != 128 && power.BatteryFlag != 255;
#elif defined(__linux__)
  cpu_set_t set;
  CPU_ZERO(&set);
  if (sched_getaffinity(0, sizeof(set), &set) == 0 && CPU_COUNT(&set) > 0) facts.processors = uint32_t(CPU_COUNT(&set));
  // The kernel's own estimate (MemAvailable): free memory and the caches it can drop.
  if (FILE* f = std::fopen("/proc/meminfo", "r")) {
    char line[128];
    unsigned long long kb = 0;
    while (std::fgets(line, sizeof(line), f) && std::sscanf(line, "MemAvailable: %llu kB", &kb) != 1) {
    }
    std::fclose(f);
    facts.available_memory = uint64_t(kb) * 1024;
  }
  // A battery of the system's own: power_supply scope "Device" is a mouse's or a controller's.
  std::error_code ec;
  for (const auto& entry : std::filesystem::directory_iterator("/sys/class/power_supply", ec)) {
    auto read = [&](const char* name) {
      std::ifstream file(entry.path() / name);
      std::string value;
      std::getline(file, value);
      return value;
    };
    if (read("type") == "Battery" && read("scope") != "Device") facts.battery = true;
  }
#endif
  return facts;
}

bool host_topology(Primitive host_type, VkPrimitiveTopology& out) {
  switch (host_type) {
    case Primitive::kPointList: out = VK_PRIMITIVE_TOPOLOGY_POINT_LIST; return true;
    case Primitive::kLineList: out = VK_PRIMITIVE_TOPOLOGY_LINE_LIST; return true;
    case Primitive::kLineStrip: out = VK_PRIMITIVE_TOPOLOGY_LINE_STRIP; return true;
    case Primitive::kTriangleList: out = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST; return true;
    case Primitive::kTriangleStrip: out = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP; return true;
    default: return false;
  }
}

bool restart_enabled(VkPrimitiveTopology topology) {
  // DiligentCore's PipelineStateVkImpl: strips and strips with adjacency. The host never draws the latter.
  return topology == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP || topology == VK_PRIMITIVE_TOPOLOGY_LINE_STRIP ||
         topology == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP_WITH_ADJACENCY ||
         topology == VK_PRIMITIVE_TOPOLOGY_LINE_STRIP_WITH_ADJACENCY;
}

bool Pipelines::Key::operator==(const Key& o) const { return !std::memcmp(this, &o, sizeof(*this)); }

size_t Pipelines::KeyHash::operator()(const Key& key) const {
  // Eight bytes at a time, then a mix: asked at every draw whose pipeline is not the last one's.
  uint64_t words[sizeof(Key) / 8];
  static_assert(sizeof(words) == sizeof(Key));
  std::memcpy(words, &key, sizeof(key));
  uint64_t h = 0xCBF29CE484222325ull;
  for (uint64_t word : words) {
    h = (h ^ word) * 0x9E3779B97F4A7C15ull;
    h ^= h >> 32;
  }
  return size_t(mix(h));
}

bool Pipelines::OverKey::operator==(const OverKey& o) const { return !std::memcmp(this, &o, sizeof(*this)); }

size_t Pipelines::OverKeyHash::operator()(const OverKey& key) const {
  return size_t(mix(uint64_t(KeyHash()(key.key)) ^ mix(key.fragment) ^ (mix(key.set3) << 1)));
}

bool Pipelines::create(backend::Device& device, std::string* error, uint32_t threads, uint32_t memory_parts) {
  destroy();
  device_ = &device;
  const auto& fn = device.fn;
  auto failed = [&](const char* what, VkResult result) {
    if (error) *error = std::string(what) + ": " + backend::result_name(result);
    destroy();
    return false;
  };

  cache_ = new_cache({});
  if (!cache_) return failed("vkCreatePipelineCache", VK_ERROR_OUT_OF_HOST_MEMORY);
  feedback_ = device.api >= VK_API_VERSION_1_3;  // VkPipelineCreationFeedbackCreateInfo
  constexpr uint32_t kNvidia = 0x10DE;
  driver_keeps_ = device.properties.vendorID == kNvidia;

  VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  VkResult result = fn.vkCreateDescriptorSetLayout(device.handle, &info, nullptr, &empty_);
  if (result != VK_SUCCESS) return failed("the empty descriptor set layout", result);

  // Set 0: the guest memory, for both stages (no EDRAM binding: no fragment shader interlock). One storage buffer,
  // or an array of 2 or 4 when the device's maxStorageBufferRange is below 512 MB (N07; the translator's
  // GetSharedMemoryStorageBufferCountLog2).
  if (memory_parts != 1 && memory_parts != 2 && memory_parts != 4) {
    if (error) *error = "the guest memory takes 1, 2 or 4 storage buffers";
    destroy();
    return false;
  }
  VkDescriptorSetLayoutBinding shared{};
  shared.binding = 0;
  shared.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
  shared.descriptorCount = memory_parts_ = memory_parts;
  shared.stageFlags = kGuestStages;
  info.bindingCount = 1;
  info.pBindings = &shared;
  result = fn.vkCreateDescriptorSetLayout(device.handle, &info, nullptr, &shared_memory_);
  if (result != VK_SUCCESS) return failed("the guest memory descriptor set layout", result);

  // Set 1: the five constant buffers with the SDK's stages (no tessellation or geometry stages here), and last frame's
  // vertex floats of the motion shaders. Dynamic uniform buffers: the draws bind one set with their offsets into the
  // constant ring (constant_buffers.h). The translated SPIR-V is the same for either type.
  VkDescriptorSetLayoutBinding constants[kConstantsBindings]{};
  for (uint32_t i = 0; i < kConstantsBindings; ++i) {
    constants[i].binding = i;
    constants[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    constants[i].descriptorCount = 1;
    constants[i].stageFlags = kGuestStages;
  }
  constants[kConstantsFloatVertex].stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
  constants[kConstantsFloatPixel].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
  constants[kConstantsPrevious].stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
  info.bindingCount = kConstantsBindings;
  info.pBindings = constants;
  result = fn.vkCreateDescriptorSetLayout(device.handle, &info, nullptr, &constants_);
  if (result != VK_SUCCESS) return failed("the constants descriptor set layout", result);
  stop_ = false;
  cancelled_ = 0;
  if (threads) processors_ = this_machine(device).processors;
  hands_ = std::make_unique<Hand[]>(threads);
  for (uint32_t i = 0; i < threads; ++i) workers_.emplace_back([this, i] { work(i); });
  if (threads && device.pool) {
    device.pool->set_workers({[this] {
                                { std::lock_guard<std::mutex> hold(lock_); }  // or one that is about to wait misses it
                                wake_.notify_one();
                              },
                              [this](bool waits) {
                                std::lock_guard<std::mutex> hold(lock_);
                                if (waits ? !waiting_++ : !--waiting_) apply_priority();
                              }});
  }
  return true;
}

void Pipelines::stop() {
  {
    std::lock_guard<std::mutex> hold(lock_);
    stop_ = true;
    auto cancel = [&](Pipeline& p) {
      p.result = VK_INCOMPLETE;
      p.status.store(2, std::memory_order_release);
      ++cancelled_;
    };
    for (const Job& job : jobs_) cancel(*job.pipeline);
    jobs_.clear();
    now_.clear();
    auto cancel_all = [&](std::deque<Task>& queue) {
      for (const Task& task : queue) {
        Pipeline* const p = task.pipeline;
        if (!p || p->turn == Turn::kAsked || !p->later.exchange(false)) continue;
        cancel(*p);
        ++counts_[size_t(p->turn)].failed;
      }
      queue.clear();
    };
    for (std::deque<Task>& queue : of_map_) cancel_all(queue);
    for (std::deque<Task>& queue : turns_) cancel_all(queue);
  }
  wake_.notify_all();
  for (std::thread& worker : workers_) worker.join();
  resting_.clear();
  kept_.clear();
  if (!workers_.empty() && device_->pool) device_->pool->end_workers();
  workers_.clear();
  worker_handles_.clear();
  idle_.notify_all();
}

void Pipelines::destroy() {
  if (!device_) return;
  stop();
  const auto& fn = device_->fn;
  const VkDevice d = device_->handle;
  last_pipeline_ = nullptr;
  new_.clear();
  new_count_ = 0;
  keep_new_ = low_ = held_ = false;
  scene_ = Scene::kMenu, map_ = played_ = 0, pieces_ms_ = 0, pieces_ = 0;
  for (Counts& counts : counts_) counts.asked = counts.made = counts.failed = counts.cached = 0;
  for (auto& [key, pipeline] : pipelines_) {
    if (pipeline->pipeline) fn.vkDestroyPipeline(d, pipeline->pipeline, nullptr);
  }
  pipelines_.clear();
  for (auto& [key, pipeline] : overs_) {
    if (pipeline->pipeline) fn.vkDestroyPipeline(d, pipeline->pipeline, nullptr);
  }
  overs_.clear();
  for (auto& [key, layout] : over_layouts_) {
    if (layout->layout) fn.vkDestroyPipelineLayout(d, layout->layout, nullptr);
  }
  over_layouts_.clear();
  for (auto& [key, layout] : layouts_) {
    if (layout->layout) fn.vkDestroyPipelineLayout(d, layout->layout, nullptr);
  }
  layouts_.clear();
  for (auto& [key, set_layout] : texture_layouts_) fn.vkDestroyDescriptorSetLayout(d, set_layout, nullptr);
  texture_layouts_.clear();
  shaders_.clear();
  variants_.clear();
  words_source_ = nullptr;
  words_bytes_ = 0;
  words_count_ = words_again_ = 0;
  by_index_.clear();
  set_numbers_.clear();
  for (VkDescriptorSetLayout* set_layout : {&empty_, &shared_memory_, &constants_}) {
    if (*set_layout) fn.vkDestroyDescriptorSetLayout(d, *set_layout, nullptr);
    *set_layout = VK_NULL_HANDLE;
  }
  cache_.reset();
  no_cache_.clear();
  create_ns_ = 0;
  device_ = nullptr;
}

const Pipelines::Shader* Pipelines::find_shader(const bf_shaders::TranslationKey& key, bool* known) const {
  const auto found = shaders_.find(key);
  if (known) *known = found != shaders_.end();
  return found != shaders_.end() && found->second->good ? found->second.get() : nullptr;
}

const Pipelines::Shader* Pipelines::shader(const bf_shaders::TranslationKey& key, std::vector<uint8_t>&& spirv,
                                           std::string* error) {
  auto found = shaders_.find(key);
  if (found != shaders_.end()) return found->second->good ? found->second.get() : nullptr;
  auto made = std::make_unique<Shader>();
  Shader& s = *made;
  s.key = key;
  s.index = uint32_t(by_index_.size());
  shaders_.emplace(key, std::move(made));
  by_index_.push_back(&s);
  return take_words(s, std::move(spirv), error) ? &s : nullptr;
}

bool Pipelines::take_words(Shader& s, std::vector<uint8_t>&& spirv, std::string* error) {
  if (spirv.size() % 4 || spirv.size() < 20) {
    if (error) *error = "not a SPIR-V module";
    return false;
  }
  auto words = std::make_shared<Spirv>();
  words->bytes = std::move(spirv);  // of the heap, so its words are aligned
  std::string why;
  if (!read_shader_info(words->data(), words->size(), s.info, &why)) {
    if (error) *error = why;
    return false;
  }
  if (s.info.stage != (s.key.type == uint8_t(bf_shaders::ShaderType::kVertex) ? ShaderStage::kVertex
                                                                               : ShaderStage::kPixel)) {
    if (error) *error = "the module's stage is not the key's";
    return false;
  }
  if (s.info.shared_memory && s.info.memory_parts != memory_parts_) {
    if (error) *error = "the module splits the guest memory into other parts than the device binds";
    return false;
  }
  if (!s.info.textures.empty() || !s.info.samplers.empty()) {
    std::vector<uint32_t> binds{uint32_t(s.info.stage)};
    for (const TextureBinding& t : s.info.textures) {
      binds.push_back(t.fetch_constant | uint32_t(t.dimension) << 8 | uint32_t(t.is_signed) << 16);
    }
    for (const SamplerBinding& b : s.info.samplers) {
      binds.push_back(1u << 31 | b.fetch_constant | uint32_t(b.mag_filter) << 8 | uint32_t(b.min_filter) << 12 |
                      uint32_t(b.mip_filter) << 16 | uint32_t(b.aniso_filter) << 20);
    }
    s.info.set_number = set_numbers_.try_emplace(std::move(binds), uint32_t(set_numbers_.size()) + 1).first->second;
  }
  s.good = true;
  s.length = uint32_t(words->size());
  if (s.info.stage == ShaderStage::kPixel) s.asks = bf_shaders::DrawFactsAsked(words->data(), words->size(), &s.reads);
  s.content = backend::program_hash(words->data(), words->size());
  std::lock_guard<std::mutex> hold(words_lock_);
  words_bytes_ += words->bytes.size();
  ++words_count_;
  s.words = std::move(words);
  s.asked = std::chrono::steady_clock::now();
  return true;
}

Pipelines::Words Pipelines::words(const Shader& s) const {
  {
    std::lock_guard<std::mutex> hold(words_lock_);
    s.asked = std::chrono::steady_clock::now();
    if (s.words) return s.words;
  }
  // Outside the lock: two threads that want the same do the work twice, and one of the results stays.
  auto made = std::make_shared<Spirv>();
  if (!s.good || s.variant || !words_source_ || !words_source_(s.key, made->bytes)) return nullptr;
  std::lock_guard<std::mutex> hold(words_lock_);
  ++words_again_;
  if (!s.words) {
    words_bytes_ += made->bytes.size();
    ++words_count_;
    s.words = std::move(made);
  }
  return s.words;
}

void Pipelines::drop_words(double seconds) {
  if (!words_source_) return;
  const auto now = std::chrono::steady_clock::now();
  std::vector<Words> gone;  // whose last holder this may be: given back outside the lock
  {
    std::lock_guard<std::mutex> hold(words_lock_);
    for (const auto& [key, shader] : shaders_) {
      const Shader& s = *shader;
      if (!s.words || std::chrono::duration<double>(now - s.asked).count() < seconds) continue;
      words_bytes_ -= s.words->bytes.size();
      --words_count_;
      gone.push_back(std::move(s.words));
    }
  }
}

Pipelines::WordsHeld Pipelines::words_held() const {
  std::lock_guard<std::mutex> hold(words_lock_);
  return {words_count_, words_again_, words_bytes_};
}

VkResult Pipelines::make_module(const Shader& s, VkShaderModule* module) const {
  const Words of = words(s);
  if (!of) return VK_ERROR_OUT_OF_HOST_MEMORY;  // no fault of the driver's, so it is no refusal for later runs
  VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  info.codeSize = of->bytes.size();
  info.pCode = of->data();
  return device_->direct().vkCreateShaderModule(device_->handle, &info, nullptr, module);
}

const Pipelines::Shader* Pipelines::variant(const Shader& base, uint32_t id, bool* known) const {
  const auto found = variants_.find(uint64_t(base.index) << 32 | id);
  if (known) *known = found != variants_.end();
  return found != variants_.end() && found->second->good ? found->second.get() : nullptr;
}

const Pipelines::Shader* Pipelines::add_variant(const Shader& base, uint32_t id, const uint32_t* words, size_t count,
                                                std::string* error) {
  if (!device_ || !id || base.variant) {
    if (error) *error = "a variant needs a number, and a translation to be made from";
    return nullptr;
  }
  bool known = false;
  if (const Shader* s = variant(base, id, &known); known) return s;
  Shader& s = *variants_.emplace(uint64_t(base.index) << 32 | id, std::make_unique<Shader>()).first->second;
  s.key = base.key;
  s.variant = id;
  s.index = uint32_t(by_index_.size());
  by_index_.push_back(&s);
  if (!words || count < 5) {
    if (error) *error = "the change does not fit the shader";
    return nullptr;
  }
  const uint8_t* const bytes = reinterpret_cast<const uint8_t*>(words);
  return take_words(s, std::vector<uint8_t>(bytes, bytes + 4 * count), error) ? &s : nullptr;
}

VkDescriptorSetLayout Pipelines::texture_layout(bool vertex, uint32_t textures, uint32_t samplers) {
  // The SDK's GetTextureDescriptorSetLayout: the images at 0 to T minus 1, the samplers after them.
  if (!textures && !samplers) return empty_;
  const uint64_t key = uint64_t(vertex) << 63 | uint64_t(textures) << 32 | samplers;
  auto found = texture_layouts_.find(key);
  if (found != texture_layouts_.end()) return found->second;
  std::vector<VkDescriptorSetLayoutBinding> bindings(textures + samplers);
  for (uint32_t i = 0; i < textures + samplers; ++i) {
    VkDescriptorSetLayoutBinding& b = bindings[i];
    b = {};
    b.binding = i;
    b.descriptorType = i < textures ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : VK_DESCRIPTOR_TYPE_SAMPLER;
    b.descriptorCount = 1;
    b.stageFlags = vertex ? VK_SHADER_STAGE_VERTEX_BIT : VK_SHADER_STAGE_FRAGMENT_BIT;
  }
  VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  info.bindingCount = uint32_t(bindings.size());
  info.pBindings = bindings.data();
  VkDescriptorSetLayout layout = VK_NULL_HANDLE;
  if (device_->fn.vkCreateDescriptorSetLayout(device_->handle, &info, nullptr, &layout) != VK_SUCCESS) {
    return VK_NULL_HANDLE;
  }
  texture_layouts_.emplace(key, layout);
  return layout;
}

const Pipelines::Layout* Pipelines::layout(const ShaderInfo& vertex, const ShaderInfo* pixel) {
  const uint32_t tv = uint32_t(vertex.textures.size()), sv = uint32_t(vertex.samplers.size());
  const uint32_t tp = pixel ? uint32_t(pixel->textures.size()) : 0, sp = pixel ? uint32_t(pixel->samplers.size()) : 0;
  if ((tv | sv | tp | sp) > 0xFFFF) return nullptr;
  const uint64_t key = uint64_t(tv) << 48 | uint64_t(sv) << 32 | uint64_t(tp) << 16 | sp;
  auto found = layouts_.find(key);
  if (found != layouts_.end()) return found->second.get();
  auto made = std::make_unique<Layout>();
  made->textures_vertex = tv;
  made->samplers_vertex = sv;
  made->textures_pixel = tp;
  made->samplers_pixel = sp;
  made->sets[kSetSharedMemory] = shared_memory_;
  made->sets[kSetConstants] = constants_;
  made->sets[kSetTexturesVertex] = texture_layout(true, tv, sv);
  made->sets[kSetTexturesPixel] = texture_layout(false, tp, sp);
  if (!made->sets[kSetTexturesVertex] || !made->sets[kSetTexturesPixel]) return nullptr;
  return layouts_.emplace(key, std::move(made)).first->second.get();
}

VkResult Pipelines::make_layout(const Layout& of) const {
  std::lock_guard<std::mutex> hold(layout_lock_);
  if (of.layout) return VK_SUCCESS;
  VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  info.setLayoutCount = kSetCount;
  info.pSetLayouts = of.sets;
  const VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, kOverPushBytes};
  info.pushConstantRangeCount = of.push ? 1 : 0;
  info.pPushConstantRanges = of.push ? &push : nullptr;
  VkPipelineLayout made = VK_NULL_HANDLE;
  const VkResult result = device_->fn.vkCreatePipelineLayout(device_->handle, &info, nullptr, &made);
  if (result == VK_SUCCESS) of.layout = made;
  return result;
}

bool Pipelines::admit(const FixedState& state, const VkFormat formats[5], VkPrimitiveTopology topology,
                      const Shader& vertex, const Shader* pixel, Refusal* refusal) {
  auto refuse = [&](Refusal why) {
    if (refusal) *refusal = why;
    return false;
  };
  if (vertex.info.stage != ShaderStage::kVertex || (pixel && pixel->info.stage != ShaderStage::kPixel)) {
    return refuse(Refusal::kStage);
  }
  // The render pass's color slots end at the last one drawn, and the depth slot is there only when drawn: the
  // blend attachments and the subpass must agree (Targets::pass makes the subpass that way).
  uint32_t last = 0;
  for (uint32_t i = 0; i < 4; ++i) {
    if (formats[i] != VK_FORMAT_UNDEFINED) last = i + 1;
  }
  if (last != state.color_targets || (formats[4] != VK_FORMAT_UNDEFINED) != (state.depth_target != 0)) {
    return refuse(Refusal::kTargets);
  }
  if (topology != VK_PRIMITIVE_TOPOLOGY_POINT_LIST && topology != VK_PRIMITIVE_TOPOLOGY_LINE_LIST &&
      topology != VK_PRIMITIVE_TOPOLOGY_LINE_STRIP && topology != VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST &&
      topology != VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP) {
    return refuse(Refusal::kTopology);
  }
  return true;
}

const Pipelines::Pipeline* Pipelines::answer(const Pipeline& p, Refusal* refusal) {
  Refusal why = Refusal::kNone;
  switch (p.status.load(std::memory_order_acquire)) {
    case 0: why = Refusal::kCompiling; break;
    case 1: return &p;
    default:
      why = !p.layout ? Refusal::kLayout
            : p.result == VK_ERROR_FEATURE_NOT_PRESENT ? Refusal::kMemoryWrite
                                                       : Refusal::kCreate;
  }
  if (refusal) *refusal = why;
  return nullptr;
}

VkResult Pipelines::hindrance(const Pipeline& p) const {
  const backend::Features& features = device_->features;
  if (!p.layout) return VK_ERROR_INITIALIZATION_FAILED;
  const bool writes = (p.vertex->info.shared_memory_writable && !features.vertex_pipeline_stores_and_atomics) ||
                      (p.pixel && p.pixel->info.shared_memory_writable && !features.fragment_stores_and_atomics);
  return writes ? VK_ERROR_FEATURE_NOT_PRESENT : VK_SUCCESS;
}

bool Pipelines::can_be_made(const Key& key, Pipeline& p, VkRenderPass compatible) {
  p.depth_bias = key.state.depth_bias_constant != 0;
  p.compatible = compatible;
  p.result = hindrance(p);
  if (p.result == VK_SUCCESS) return true;
  p.status.store(2, std::memory_order_release);
  return false;
}

void Pipelines::launch(const Key& key, Pipeline& p, VkRenderPass compatible) {
  if (!can_be_made(key, p, compatible)) return;
  if (workers_.empty()) return build(key, p, compatible, cache_.get());
  {
    std::lock_guard<std::mutex> hold(lock_);
    p.asked = std::chrono::steady_clock::now();
    jobs_.push_back({key, &p, compatible, p.asked});
  }
  wake_.notify_one();
}

void Pipelines::hurry(const Pipeline& asked) {
  Pipeline& p = const_cast<Pipeline&>(asked);  // one of pipelines_, which nobody else has to write to
  if (!p.later.load(std::memory_order_relaxed)) {
    if (p.status.load(std::memory_order_acquire) || workers_.empty()) return;
    std::lock_guard<std::mutex> hold(lock_);  // a worker makes it already
    if (!p.asked.time_since_epoch().count()) p.asked = std::chrono::steady_clock::now();
    return;
  }
  if (workers_.empty()) {
    p.later.store(false, std::memory_order_relaxed);
    return build(*p.key, p, p.compatible, cache_.get());
  }
  {
    std::lock_guard<std::mutex> hold(lock_);
    // A worker that has taken it for good took it out of `later` too.
    if (!p.later.load(std::memory_order_relaxed) || p.wanted) return;
    p.asked = std::chrono::steady_clock::now();
    --counts_[size_t(p.turn)].asked;  // it is a draw's now
    p.turn = Turn::kAsked;
    if (p.in_hand) {
      p.wanted = true;
      return;
    }
    p.later.store(false, std::memory_order_relaxed);
    jobs_.push_back({*p.key, &p, p.compatible, p.asked});
  }
  wake_.notify_one();
}

void Pipelines::give_turn(const Pipeline& prepared, Turn turn, Need need) {
  if (turn == Turn::kAsked || held_ || !prepared.later.load(std::memory_order_relaxed)) return;
  Pipeline& p = const_cast<Pipeline&>(prepared);
  Counts& counts = counts_[size_t(turn)];
  if (workers_.empty()) {
    if (turn == Turn::kDriver) return;  // nobody is there to do it beside the game
    p.later.store(false, std::memory_order_relaxed);
    bool hit = false;
    build(*p.key, p, p.compatible, cache_.get(), &hit);
    ++counts.asked, ++(p.made() ? counts.made : counts.failed), counts.cached += hit;
    return;
  }
  {
    std::lock_guard<std::mutex> hold(lock_);
    if (!p.later.load(std::memory_order_relaxed) || p.in_hand || p.turn <= turn) return;  // it has a sooner one
    p.stored = need.stored;
    const bool rests = turn == Turn::kLevel && p.stored && maps_rest();  // nobody waits for this one
    --counts_[size_t(p.turn)].asked;
    p.turn = rests ? Turn::kAsked : turn;
    ++counts_[size_t(p.turn)].asked;
    queue_of(turn, need).push_back({nullptr, &p, {}, need});
  }
  wake_.notify_one();
}

void Pipelines::add(Turn turn, const void* owner, std::function<void()> work, bool now, Need need) {
  if (workers_.empty()) return work();
  need.stored = false;
  {
    std::lock_guard<std::mutex> hold(lock_);
    (now ? now_ : queue_of(turn, need)).push_back({owner, nullptr, [work = std::move(work)](Make) { work(); }, need});
  }
  wake_.notify_one();
}

void Pipelines::add_of_map(const void* owner, std::function<void(Make)> work, Need need) {
  if (workers_.empty()) return work(Make::kKeep);
  {
    std::lock_guard<std::mutex> hold(lock_);
    queue_of(Turn::kLevel, need).push_back({owner, nullptr, std::move(work), need, true});
  }
  wake_.notify_one();
}

void Pipelines::set_map(uint8_t map) {
  std::deque<Task> gone;
  {
    std::lock_guard<std::mutex> hold(lock_);
    if (map_ == map) return;
    map_ = map;
    // What the last map has left stays ahead of the others'.
    std::deque<Task> all;
    std::deque<Task>& level = turns_[size_t(Turn::kLevel)];
    for (std::deque<Task>* const from : {&of_map_[0], &of_map_[1], &of_map_[2], &level, &resting_}) {
      for (Task& task : *from) all.push_back(std::move(task));
      from->clear();
    }
    for (Task& task : all) queue_of(Turn::kLevel, task.need).push_back(std::move(task));
    // Without a map to come the last one's stay.
    for (Task& task : std::exchange(kept_, {})) (map && !(task.need.maps & map) ? gone : kept_).push_back(std::move(task));
  }
  wake_.notify_all();
  for (Task& task : gone) task.work(Make::kLetGo);
  std::lock_guard<std::mutex> hold(lock_);
  for (Task& task : gone) resting_.push_back(std::move(task));
}

void Pipelines::store_is_new() {
  {
    std::lock_guard<std::mutex> hold(lock_);
    for (Task& task : std::exchange(resting_, {})) {
      task.need.stored = false;
      queue_of(Turn::kLevel, task.need).push_back(std::move(task));
    }
  }
  wake_.notify_all();
}

bool Pipelines::stored(const Pipeline& prepared) const {
  std::lock_guard<std::mutex> hold(lock_);
  return prepared.stored || (driver_keeps_ && prepared.made());
}

size_t Pipelines::resting() const {
  std::lock_guard<std::mutex> hold(lock_);
  return resting_.size();
}

uint32_t Pipelines::effects_left(backend::Pool::Turn turn) const {
  return busy_effects_[size_t(turn)] + (device_->pool ? device_->pool->left(turn) : 0);
}

uint32_t Pipelines::first_left() const {
  std::lock_guard<std::mutex> hold(lock_);
  if (workers_.empty()) return 0;
  return uint32_t(of_map_[0].size()) + busy_map_[0] + effects_left(backend::Pool::Turn::kNext);
}

double Pipelines::map_left_ms() const {
  std::lock_guard<std::mutex> hold(lock_);
  if (workers_.empty()) return 0.0;
  size_t left = effects_left(backend::Pool::Turn::kNext);
  for (uint32_t i = 0; i < 2; ++i) left += of_map_[i].size() + busy_map_[i];
  constexpr double kUnknown = 100.0;  // before the first is done
  return double(left) * (pieces_ ? pieces_ms_ / pieces_ : kUnknown) / double(workers_.size());
}

void Pipelines::drop(const void* owner) {
  std::unique_lock<std::mutex> hold(lock_);
  const auto theirs = [&](const Task& task) { return task.owner == owner; };
  for (std::deque<Task>* const queue : {&now_, &resting_, &kept_}) std::erase_if(*queue, theirs);
  for (std::deque<Task>& queue : of_map_) std::erase_if(queue, theirs);
  for (std::deque<Task>& queue : turns_) std::erase_if(queue, theirs);
  idle_.wait(hold, [&] { return std::ranges::find(running_, owner) == running_.end(); });
}

static Pipelines::Key pipeline_key(const FixedState& state, const VkFormat formats[5], VkPrimitiveTopology topology,
                                   uint32_t vertex, uint32_t pixel, uint32_t samples) {
  Pipelines::Key key;
  std::memset(&key, 0, sizeof(key));
  key.state = state;
  // DiligentCore's RasterizerStateDesc_To_VkRasterizationStateCI: the bias is on when either part is not zero (a NaN
  // slope is not zero, so it is on). The values are the draw's (HostDraws::bind).
  key.state.depth_bias_constant = state.depth_bias_constant != 0 || state.depth_bias_slope != 0.0f;
  key.state.depth_bias_slope = 0.0f;
  for (uint32_t i = 0; i < 5; ++i) key.formats[i] = uint32_t(formats[i]);
  key.vertex = vertex;
  key.pixel = pixel;
  key.topology = uint8_t(topology);
  key.samples = uint8_t(samples == 4 ? 4 : samples == 2 ? 2 : 1);  // the twins of host MSAA (T-0222), else 1
  return key;
}

const Pipelines::Pipeline* Pipelines::get(const FixedState& state, const VkFormat formats[5],
                                          VkPrimitiveTopology topology, const Shader& vertex, const Shader* pixel,
                                          VkRenderPass compatible, Refusal* refusal, uint32_t samples) {
  const Pipeline* const p = look(state, formats, topology, vertex, pixel, compatible, refusal, samples);
  if (!p) return nullptr;
  hurry(*p);
  return answer(*p, refusal);
}

const Pipelines::Pipeline* Pipelines::look(const FixedState& state, const VkFormat formats[5],
                                           VkPrimitiveTopology topology, const Shader& vertex, const Shader* pixel,
                                           VkRenderPass compatible, Refusal* refusal, uint32_t samples) {
  if (refusal) *refusal = Refusal::kNone;
  if (!admit(state, formats, topology, vertex, pixel, refusal)) return nullptr;
  const Key key = pipeline_key(state, formats, topology, vertex.index, pixel ? pixel->index : UINT32_MAX, samples);
  if (!last_pipeline_ || !(key == last_key_)) {
    bool fresh = false;
    Pipeline& p = entry(key, vertex, pixel, topology, fresh);
    last_key_ = key;
    last_pipeline_ = &p;
    if (fresh) {
      ++new_count_;
      if (keep_new_ && !vertex.variant && !(pixel && pixel->variant)) {
        Asked asked{state, {}, topology, samples > 1 ? samples : 1, vertex.key, {}};
        for (uint32_t i = 0; i < 5; ++i) asked.formats[i] = formats[i];
        if (pixel) asked.pixel = pixel->key;
        new_.emplace_back(&p, asked);
      }
      launch(key, p, compatible);
    }
  }
  return last_pipeline_;
}

Pipelines::Pipeline& Pipelines::entry(const Key& key, const Shader& vertex, const Shader* pixel,
                                      VkPrimitiveTopology topology, bool& fresh) {
  const auto [at, added] = pipelines_.try_emplace(key);
  fresh = added;
  if (!added) return *at->second;
  at->second = std::make_unique<Pipeline>();
  Pipeline& p = *at->second;
  p.vertex = &vertex;
  p.pixel = pixel;
  p.topology = topology;
  p.restart = restart_enabled(topology);
  p.layout = layout(vertex.info, pixel ? &pixel->info : nullptr);
  p.key = &at->first;
  return p;
}

const Pipelines::Pipeline* Pipelines::prepare(const FixedState& state, const VkFormat formats[5],
                                              VkPrimitiveTopology topology, const Shader& vertex, const Shader* pixel,
                                              VkRenderPass compatible, uint32_t samples, Turn turn) {
  if (!device_ || !admit(state, formats, topology, vertex, pixel, nullptr)) return nullptr;
  const Key key = pipeline_key(state, formats, topology, vertex.index, pixel ? pixel->index : UINT32_MAX, samples);
  bool fresh = false;
  Pipeline& p = entry(key, vertex, pixel, topology, fresh);
  if (!fresh) return nullptr;
  if (can_be_made(key, p, compatible)) {
    p.later.store(true, std::memory_order_relaxed);
    give_turn(p, turn);
  } else {
    ++counts_[size_t(turn)].asked, ++counts_[size_t(turn)].failed;
  }
  return &p;
}

Pipelines::Prepared Pipelines::prepared(Turn turn) const {
  const Counts& counts = counts_[size_t(turn)];
  Prepared out;
  out.made = counts.made.load(std::memory_order_relaxed);
  out.failed = counts.failed.load(std::memory_order_relaxed);
  out.asked = counts.asked.load(std::memory_order_relaxed);
  out.cached = counts.cached.load(std::memory_order_relaxed);
  out.hits_known = feedback_;
  return out;
}

const Pipelines::Pipeline* Pipelines::made_as(VkPipeline handle) const {
  for (const auto& [key, pipeline] : pipelines_) {
    if (pipeline->pipeline == handle) return pipeline.get();
  }
  return nullptr;
}

bool Pipelines::refused_by_driver(const Pipeline& p) {
  if (p.status.load(std::memory_order_acquire) != 2) return false;
  switch (p.result) {
    case VK_INCOMPLETE:  // cancelled
    case VK_ERROR_OUT_OF_HOST_MEMORY:
    case VK_ERROR_OUT_OF_DEVICE_MEMORY:
    case VK_ERROR_DEVICE_LOST: return false;
    default: return true;
  }
}

void Pipelines::take_slow(std::vector<Slow>& out) {
  out.clear();
  std::lock_guard<std::mutex> hold(lock_);
  out.swap(slow_list_);
}

void Pipelines::take_new(std::vector<Asked>& made, std::vector<Asked>& failed) {
  size_t kept = 0;
  for (size_t i = 0; i < new_.size(); ++i) {
    const Pipeline& p = *new_[i].first;
    const uint8_t status = p.status.load(std::memory_order_acquire);
    if (!status) {
      if (kept != i) new_[kept] = new_[i];
      ++kept;
    } else if (status == 1) {
      made.push_back(new_[i].second);
    } else if (refused_by_driver(p)) {
      failed.push_back(new_[i].second);
    }
  }
  new_.resize(kept);
}

Pipelines::Cache Pipelines::new_cache(const std::vector<uint8_t>& data) const {
  VkPipelineCacheCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
  info.initialDataSize = data.size();
  info.pInitialData = data.empty() ? nullptr : data.data();
  VkPipelineCache made = VK_NULL_HANDLE;
  if (device_->fn.vkCreatePipelineCache(device_->handle, &info, nullptr, &made) != VK_SUCCESS) return nullptr;
  return Cache(made, [device = device_](VkPipelineCache gone) {
    device->fn.vkDestroyPipelineCache(device->handle, gone, nullptr);
  });
}

bool Pipelines::load_cache(const std::vector<uint8_t>& data) {
  if (!device_ || data.empty() || !pipelines_.empty() || !overs_.empty()) return false;
  Cache next = new_cache(data);
  if (!next) return false;
  std::lock_guard<std::mutex> hold(lock_);
  cache_.swap(next);
  return true;
}

std::vector<uint8_t> Pipelines::cache_data() const {
  Cache cache;
  {
    std::lock_guard<std::mutex> hold(lock_);
    cache = cache_;
  }
  if (!device_ || !cache) return no_cache_;
  std::vector<uint8_t> data;
  // Vulkan's cache is synchronized by itself. One made between the two calls makes the data larger: asked again.
  for (int tries = 0; tries < 4; ++tries) {
    size_t size = 0;
    if (device_->fn.vkGetPipelineCacheData(device_->handle, cache.get(), &size, nullptr) != VK_SUCCESS || !size) break;
    data.resize(size);
    const VkResult result = device_->fn.vkGetPipelineCacheData(device_->handle, cache.get(), &size, data.data());
    if (result == VK_SUCCESS) {
      data.resize(size);
      return data;
    }
    if (result != VK_INCOMPLETE) break;
  }
  data.clear();
  return data;
}

void Pipelines::release_cache(bool none) {
  if (!device_ || !cache_) return;
  Cache other = new_cache({});
  if (!other) return;
  {
    std::lock_guard<std::mutex> hold(lock_);
    cache_.swap(other);
  }
  other.reset();
  if (!none) return;
  no_cache_ = cache_data();
  std::lock_guard<std::mutex> hold(lock_);
  cache_.swap(other);
}

thread_local Pipelines::Hand* Pipelines::hand_ = nullptr;

double Pipelines::ran_ms(uint64_t thread) {
#ifdef _WIN32
  FILETIME begun, ended, kernel, user;
  if (!thread || !GetThreadTimes(reinterpret_cast<HANDLE>(uintptr_t(thread)), &begun, &ended, &kernel, &user)) return -1.0;
  const auto ticks = [](const FILETIME& t) { return double(uint64_t(t.dwHighDateTime) << 32 | t.dwLowDateTime); };
  return (ticks(kernel) + ticks(user)) / 1e4;
#else
  timespec t{};
  if (!thread || clock_gettime(clockid_t(int32_t(uint32_t(thread))), &t)) return -1.0;
  return double(t.tv_sec) * 1e3 + double(t.tv_nsec) / 1e6;
#endif
}

void Pipelines::take_in_hand(const Pipeline* p) {
  if (!hand_) return;
  hand_->pipeline = p;
#ifdef _WIN32
  if (std::exchange(hand_->helped, false)) SetThreadPriority(GetCurrentThread(), worker_priority());
#endif
  if (!p) return;
  hand_->begun = std::chrono::steady_clock::now();
  hand_->ran_before = ran_ms(hand_->thread);
}

void Pipelines::help_late() {
#ifdef _WIN32
  std::lock_guard<std::mutex> hold(lock_);
  if (!low_ || waiting_) return;
  const auto then = std::chrono::steady_clock::now() - std::chrono::duration<double, std::milli>(kLateMs);
  for (size_t i = 0; i < workers_.size(); ++i) {
    Hand& hand = hands_[i];
    if (!hand.pipeline || hand.helped || !hand.thread) continue;
    if (!hand.pipeline->asked.time_since_epoch().count() || hand.pipeline->asked > then) continue;
    hand.helped = SetThreadPriority(reinterpret_cast<HANDLE>(uintptr_t(hand.thread)), THREAD_PRIORITY_NORMAL);
  }
#endif
}

std::vector<Pipelines::Standing> Pipelines::standing(double ms) const {
  std::vector<Standing> out;
  std::lock_guard<std::mutex> hold(lock_);
  const auto now = std::chrono::steady_clock::now();
  const auto since = [&](std::chrono::steady_clock::time_point then) {
    return then.time_since_epoch().count() ? std::chrono::duration<double, std::milli>(now - then).count() : -1.0;
  };
  const auto of = [&](const Pipeline& p) {
    Standing one;
    one.vertex = p.vertex ? p.vertex->key.hash : 0, one.pixel = p.pixel ? p.pixel->key.hash : 0;
    one.asked_ms = since(p.asked);
    return one;
  };
  for (const Job& job : jobs_) {
    if (since(job.asked) > ms) out.push_back(of(*job.pipeline));
  }
  for (size_t i = 0; i < workers_.size(); ++i) {
    const Hand& hand = hands_[i];
    if (!hand.pipeline || since(hand.begun) <= ms) continue;
    Standing one = of(*hand.pipeline);
    one.held_ms = since(hand.begun);
    const double ran = ran_ms(hand.thread);
    if (ran >= 0.0 && hand.ran_before >= 0.0) one.ran_ms = ran - hand.ran_before;
    one.in_driver = hand.in_driver.load(std::memory_order_relaxed);
    out.push_back(one);
  }
  return out;
}

void Pipelines::set_low_priority(bool low) {
  std::lock_guard<std::mutex> hold(lock_);
  low_ = low;
  apply_priority();
}

void Pipelines::set_scene(Scene scene) {
  {
    std::lock_guard<std::mutex> hold(lock_);
    if (scene_ == scene) return;
    scene_ = scene;
    played_ = scene == Scene::kPlay ? map_ : 0;
  }
  wake_.notify_all();
}

uint8_t Pipelines::played() const {
  std::lock_guard<std::mutex> hold(lock_);
  return played_;
}

int Pipelines::worker_priority() const {
#ifdef _WIN32
  // While a draw waits for a pipeline the workers stand with the game's threads.
  if (waiting_) return THREAD_PRIORITY_NORMAL;
  // In play they have little to do and stand one step below. Not lower: vkCreateGraphicsPipelines takes the driver's one
  // lock several times, every submit needs it, and at the priority of other programs a worker could stand there for a
  // long time without a processor, and the picture with it.
  if (low_) return THREAD_PRIORITY_BELOW_NORMAL;
  // While the stored list is made there are nearly as many of them as processors, for seconds. They stand with the other
  // programs then, also when ours is raised (bind_render.cpp), or whoever talks beside the game would not be heard.
  const bool raised = GetPriorityClass(GetCurrentProcess()) == ABOVE_NORMAL_PRIORITY_CLASS;
  return raised ? THREAD_PRIORITY_LOWEST : THREAD_PRIORITY_NORMAL;
#else
  return 0;
#endif
}

void Pipelines::apply_priority() {
#ifdef _WIN32
  const int priority = worker_priority();
  for (const uintptr_t worker : worker_handles_) SetThreadPriority(reinterpret_cast<HANDLE>(worker), priority);
  for (size_t i = 0; i < workers_.size(); ++i) hands_[i].helped = false;  // help_late finds those that need it again
#endif
}

const Pipelines::Pipeline* Pipelines::wait_for(const Pipeline& asked, double ms, Refusal* refusal, double* waited_ms,
                                               const std::function<bool()>& enough) {
  const Pipeline* const p = &asked;
  const auto begin = std::chrono::steady_clock::now();
  {
    std::unique_lock<std::mutex> hold(lock_);
    for (auto job = jobs_.begin(); job != jobs_.end(); ++job) {
      if (job->pipeline != p) continue;
      const Job first = *job;
      jobs_.erase(job);
      jobs_.push_front(first);
      break;
    }
    if (!waiting_++) apply_priority();
    built_.wait_for(hold, std::chrono::duration<double, std::milli>(ms),
                    [&] { return p->status.load(std::memory_order_acquire) != 0 || (enough && enough()); });
    if (!--waiting_) apply_priority();
  }
  if (waited_ms) {
    *waited_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
  }
  if (refusal) *refusal = Refusal::kNone;
  return answer(*p, refusal);
}

void Pipelines::tell_waiting() {
  {
    std::lock_guard<std::mutex> hold(lock_);  // whoever begins to wait now has looked already, or looks after this
  }
  built_.notify_all();
}

const Pipelines::Layout* Pipelines::over_layout(const ShaderInfo& vertex, VkDescriptorSetLayout set3) {
  const uint32_t tv = uint32_t(vertex.textures.size()), sv = uint32_t(vertex.samplers.size());
  if ((tv | sv) > 0xFFFF || !set3) return nullptr;
  const OverLayoutKey key{uint64_t(tv) << 16 | sv, uint64_t(set3)};
  auto found = over_layouts_.find(key);
  if (found != over_layouts_.end()) return found->second.get();
  auto made = std::make_unique<Layout>();
  made->textures_vertex = tv;
  made->samplers_vertex = sv;
  made->sets[kSetSharedMemory] = shared_memory_;
  made->sets[kSetConstants] = constants_;
  made->sets[kSetTexturesVertex] = texture_layout(true, tv, sv);
  made->sets[kSetTexturesPixel] = set3;
  made->push = true;
  if (!made->sets[kSetTexturesVertex]) return nullptr;
  return over_layouts_.emplace(key, std::move(made)).first->second.get();
}

const Pipelines::Pipeline* Pipelines::get_over(const FixedState& state, VkFormat color, VkFormat depth,
                                               VkPrimitiveTopology topology, const Shader& vertex,
                                               VkShaderModule fragment, VkDescriptorSetLayout set3,
                                               VkRenderPass compatible, Refusal* refusal, uint32_t samples) {
  if (refusal) *refusal = Refusal::kNone;
  const VkFormat formats[5] = {color, VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED, depth};
  if (color == VK_FORMAT_UNDEFINED && depth == VK_FORMAT_UNDEFINED) {
    if (refusal) *refusal = Refusal::kTargets;
    return nullptr;
  }
  if (!fragment) {
    if (refusal) *refusal = Refusal::kStage;
    return nullptr;
  }
  if (!admit(state, formats, topology, vertex, nullptr, refusal)) return nullptr;
  const OverKey key{pipeline_key(state, formats, topology, vertex.index, UINT32_MAX, samples), uint64_t(fragment),
                    uint64_t(set3)};
  auto found = overs_.find(key);
  if (found != overs_.end()) return answer(*found->second, refusal);

  Pipeline& p = *overs_.emplace(key, std::make_unique<Pipeline>()).first->second;
  p.vertex = &vertex;
  p.fragment = fragment;
  p.topology = topology;
  p.restart = restart_enabled(topology);
  p.layout = over_layout(vertex.info, set3);
  launch(key.key, p, compatible);
  return answer(p, refusal);
}

void Pipelines::drop_over(VkShaderModule fragment, VkDescriptorSetLayout set3) {
  if (!device_) return;
  wait_idle();
  const auto& fn = device_->fn;
  const VkDevice d = device_->handle;
  for (auto it = overs_.begin(); it != overs_.end();) {
    const Pipeline& p = *it->second;
    const bool by_layout = set3 && p.layout && p.layout->sets[kSetTexturesPixel] == set3;
    if ((fragment && p.fragment == fragment) || by_layout) {
      if (p.pipeline) fn.vkDestroyPipeline(d, p.pipeline, nullptr);
      it = overs_.erase(it);
    } else {
      ++it;
    }
  }
  if (!set3) return;
  for (auto it = over_layouts_.begin(); it != over_layouts_.end();) {
    if (it->first.set3 == uint64_t(set3)) {
      if (it->second->layout) fn.vkDestroyPipelineLayout(d, it->second->layout, nullptr);
      it = over_layouts_.erase(it);
    } else {
      ++it;
    }
  }
}

// The first piece of a queue. The lock is open meanwhile.
Pipelines::Task Pipelines::run(std::unique_lock<std::mutex>& hold, std::deque<Task>& queue, Make make) {
  Task task = std::move(queue.front());
  queue.pop_front();
  if (task.owner) running_.push_back(task.owner);
  hold.unlock();
  if (task.pipeline) {
    make_prepared(*task.pipeline, make);
  } else {
    task.work(make);
  }
  hold.lock();
  if (task.owner) running_.erase(std::ranges::find(running_, task.owner));
  return task;
}

// One of `prepare` whose turn has come, unless a draw took it since.
void Pipelines::make_prepared(Pipeline& p, Make make) {
  Turn turn;
  Cache cache;
  {
    std::lock_guard<std::mutex> hold(lock_);
    turn = p.turn;  // kAsked: it is counted, since the driver has it in its store
    if (!p.later.load(std::memory_order_relaxed) || (make == Make::kStore && turn == Turn::kAsked)) return;
    take_in_hand(&p);
    if (make == Make::kStore) {
      p.in_hand = true;
    } else {
      p.later.store(false, std::memory_order_relaxed);
      cache = cache_;
    }
  }
  if (make == Make::kStore) return make_for_driver(p);
  bool hit = false;
  build(*p.key, p, p.compatible, cache.get(), &hit);
  cache.reset();
  Counts& counts = counts_[size_t(turn)];
  counts.cached += hit;
  ++(p.made() ? counts.made : counts.failed);
  std::lock_guard<std::mutex> hold(lock_);
  take_in_hand(nullptr);
  built_.notify_all();
}

// The driver keeps what it made in a store on the disk. A draw that asks for this one after all then waits a
// millisecond or two for it, in place of 283 (NVIDIA, the mean of the list), and the memory of those that no draw asks
// for is free: about 0.6 MB each.
void Pipelines::make_for_driver(Pipeline& p) {
  VkPipeline made = VK_NULL_HANDLE;
  const VkResult result = create_own(*p.key, p, p.compatible, VK_NULL_HANDLE, &made, nullptr);
  bool stays;
  {
    std::lock_guard<std::mutex> hold(lock_);
    take_in_hand(nullptr);
    p.in_hand = false;
    p.stored = result == VK_SUCCESS;
    if (!p.wanted) {
      Counts& counts = counts_[size_t(p.turn)];
      ++(result == VK_SUCCESS ? counts.made : counts.failed);
      p.turn = Turn::kAsked;
    }
    stays = p.wanted || result != VK_SUCCESS;
    if (stays) {
      p.later.store(false, std::memory_order_relaxed);
      p.result = result;
      p.pipeline = made;
      p.status.store(result == VK_SUCCESS ? 1 : 2, std::memory_order_release);
    }
  }
  if (stays) {
    built_.notify_all();
  } else {
    device_->fn.vkDestroyPipeline(device_->handle, made, nullptr);
  }
}

// The order of the work:
//   1. a pipeline that a draw waits for, then a twin that one waits for;
//   2. the effects that the pictures of now are drawn with, by the player's settings;
//   3. what the menu is drawn with: the shader page of a first start waits for it;
//   4. what a match asks of the effects;
//   5. what the map that is loaded next is drawn with, when that is known: first what its first pictures are. A join
//      waits for those and for 4, and for the others until they take no longer than the join itself;
//   6. what the other maps are drawn with, for the driver's store: it rests until its map comes (add);
//   7. the other effects, then the pipelines that no list names, for the driver's store too.
// From 3 on it is quiet work, which leaves the processors to the game (set_scene).
void Pipelines::work(uint32_t which) {
  name_this_thread("BF Compile");
  std::unique_lock<std::mutex> hold(lock_);
  hand_ = &hands_[which];
#ifdef _WIN32
  const HANDLE self = OpenThread(THREAD_SET_INFORMATION | THREAD_QUERY_INFORMATION, FALSE, GetCurrentThreadId());
  hand_->thread = reinterpret_cast<uintptr_t>(self);
  if (self) worker_handles_.push_back(reinterpret_cast<uintptr_t>(self));
  SetThreadPriority(GetCurrentThread(), worker_priority());
#else
  // For good, since no thread goes back up there. A draw that waits for a pipeline has left its own processor to them.
  const char* const steps = std::getenv("BF_RENDER_WORKERS_BACK");
  step_back(steps ? std::atoi(steps) : kWorkersBack);
  clockid_t clock{};
  if (!pthread_getcpuclockid(pthread_self(), &clock)) hand_->thread = uint32_t(clock);
#endif
  using Effects = backend::Pool::Turn;
  backend::Pool* const pool = device_->pool.get();
  using Clock = std::chrono::steady_clock;
  const auto count = [&](Clock::time_point begun) {
    pieces_ms_ += std::chrono::duration<double, std::milli>(Clock::now() - begun).count(), ++pieces_;
  };
  const auto effects = [&](Effects turn) {
    if (!pool || !pool->has_work(turn)) return false;
    ++busy_effects_[size_t(turn)];
    Cache cache = cache_;
    const Clock::time_point begun = Clock::now();
    hold.unlock();
    pool->work(turn, cache.get());
    cache.reset();
    hold.lock();
    count(begun);
    --busy_effects_[size_t(turn)];
    return true;
  };
  const auto from = [&](std::deque<Task>& queue, uint32_t& busy, Turn turn, bool of_map = false) {
    if (queue.empty()) return false;
    ++busy;
    const Clock::time_point begun = Clock::now();
    const bool rests = (turn == Turn::kLevel ? maps_rest() : driver_keeps_ && turn == Turn::kDriver) &&
                       (queue.front().rests || queue.front().pipeline);
    Task task = run(hold, queue, rests && !of_map ? Make::kStore : Make::kKeep);
    count(begun);
    --busy;
    if (!rests || turn != Turn::kLevel) return true;
    // Another map may be the next one by now.
    task.need.stored = true;
    if (!of_map) {
      queue_of(turn, task.need).push_back(std::move(task));
      wake_.notify_one();
    } else if (task.rests) {
      kept_.push_back(std::move(task));
    }
    return true;
  };
  const auto prepared = [&](Turn turn) { return from(turns_[size_t(turn)], busy_turns_[size_t(turn)], turn); };
  const auto of_map = [&](uint32_t part) { return from(of_map_[part], busy_map_[part], Turn::kLevel, true); };
  const auto quietly = [&](uint32_t most, auto&& any_of_it) {
    if (quiet_ >= most) return false;
    ++quiet_;
    const bool any = any_of_it();
    --quiet_;
    return any;
  };
  const auto a_draw = [&] {
    if (jobs_.empty()) return false;
    const Job job = jobs_.front();
    jobs_.pop_front();
    ++busy_;
    take_in_hand(job.pipeline);
    Cache cache = cache_;
    hold.unlock();
    build(job.key, *job.pipeline, job.compatible, cache.get());
    cache.reset();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - job.asked).count();
    hold.lock();
    if (ms > kSlowMs && slow_list_.size() < kSlowKept) {
      const Pipeline& p = *job.pipeline;
      slow_list_.push_back({p.vertex ? p.vertex->key.hash : 0, p.pixel ? p.pixel->key.hash : 0, ms});
    }
    --busy_;
    take_in_hand(nullptr);
    built_.notify_all();
    return true;
  };
  const auto next = [&] {
    if (a_draw()) return true;
    if (!now_.empty()) {
      run(hold, now_, Make::kKeep);
      return true;
    }
    if (effects(Effects::kFirst)) return true;
    const uint32_t quarter = std::max(1u, processors_ / 4);
    const auto up_to = [&](Scene last, uint32_t then) { return scene_ <= last ? UINT32_MAX : then; };
    return quietly(up_to(Scene::kLoading, quarter),
                   [&] {
                     return prepared(Turn::kPage) || effects(Effects::kNext) || of_map(0) || of_map(1) ||
                            of_map(2);
                   }) ||
           quietly(up_to(Scene::kMenu, std::min(quarter, maps_in_play_)), [&] { return prepared(Turn::kLevel); }) ||
           quietly(scene_ == Scene::kMenu ? UINT32_MAX : 0,
                   [&] { return effects(Effects::kBehind) || prepared(Turn::kDriver); });
  };
  while (!stop_) {
    if (next()) {
      idle_.notify_all();
    } else {
      wake_.wait(hold);
    }
  }
  hand_->pipeline = nullptr, hand_->thread = 0;
#ifdef _WIN32
  if (self) {
    std::erase(worker_handles_, reinterpret_cast<uintptr_t>(self));
    CloseHandle(self);
  }
#endif
}

bool Pipelines::through(Turn turn) const {
  using Effects = backend::Pool::Turn;
  std::lock_guard<std::mutex> hold(lock_);
  const auto effects = [&](Effects one) {
    return !busy_effects_[size_t(one)] && !(device_->pool && device_->pool->has_work(one));
  };
  const auto prepared = [&](Turn one) { return !busy_turns_[size_t(one)] && turns_[size_t(one)].empty(); };
  if (!effects(Effects::kFirst) || !prepared(Turn::kPage)) return false;
  if (turn == Turn::kPage) return true;
  if (!prepared(Turn::kLevel) || !effects(Effects::kNext)) return false;
  for (uint32_t i = 0; i < 3; ++i) {
    if (busy_map_[i] || !of_map_[i].empty()) return false;
  }
  return turn == Turn::kLevel || (effects(Effects::kBehind) && prepared(Turn::kDriver));
}

void Pipelines::wait_idle(bool prepared) {
  std::unique_lock<std::mutex> hold(lock_);
  idle_.wait(hold, [&] {
    if (!jobs_.empty() || busy_) return false;
    return !prepared || (now_.empty() && of_map_[0].empty() && of_map_[1].empty() && of_map_[2].empty() && running_.empty() && !quiet_ &&
                         std::ranges::all_of(turns_, [](const std::deque<Task>& queue) { return queue.empty(); }));
  });
}

VkPipeline Pipelines::make_like(const Pipeline& like, VkShaderModule fragment, bool* hit) {
  if (!device_ || !like.key || hindrance(like) != VK_SUCCESS) return VK_NULL_HANDLE;
  Cache cache;
  {
    std::lock_guard<std::mutex> hold(lock_);
    cache = cache_;
  }
  VkPipeline made = VK_NULL_HANDLE;
  const VkResult result = create_pipeline(*like.key, like, fragment, like.compatible, cache.get(), &made, hit);
  return result == VK_SUCCESS ? made : VK_NULL_HANDLE;
}

VkResult Pipelines::create_pipeline(const Key& key, const Pipeline& p, VkShaderModule fragment, VkRenderPass compatible,
                                    VkPipelineCache cache, VkPipeline* made, bool* hit) {
  const FixedState& state = key.state;
  const VkPrimitiveTopology topology = VkPrimitiveTopology(key.topology);
  if (const VkResult result = make_layout(*p.layout); result != VK_SUCCESS) return result;
  VkShaderModule vertex = VK_NULL_HANDLE;
  if (const VkResult result = make_module(*p.vertex, &vertex); result != VK_SUCCESS) return result;

  VkPipelineShaderStageCreateInfo stages[2]{};
  stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
  stages[0].module = vertex;
  stages[0].pName = "main";
  if (fragment) {
    stages[1] = stages[0];
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragment;
  }

  // The vertex shaders fetch their own vertices from guest memory.
  VkPipelineVertexInputStateCreateInfo vertex_input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};

  VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
  assembly.topology = topology;
  assembly.primitiveRestartEnable = p.restart ? VK_TRUE : VK_FALSE;

  VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
  viewport.viewportCount = 1;
  viewport.scissorCount = 1;

  VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
  raster.depthClampEnable = state.depth_clamp ? VK_TRUE : VK_FALSE;
  raster.rasterizerDiscardEnable = VK_FALSE;
  raster.polygonMode = VkPolygonMode(state.polygon_mode);
  raster.cullMode = VkCullModeFlags(state.cull_mode);
  raster.frontFace = VkFrontFace(state.front_face);
  raster.depthBiasEnable = p.depth_bias ? VK_TRUE : VK_FALSE;  // its values are the draw's, with no clamp
  raster.lineWidth = 1.0f;

  const uint32_t sample_mask = 0xFFFFFFFFu;  // DiligentCore's SampleDesc default
  VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
  multisample.rasterizationSamples = key.samples == 4 ? VK_SAMPLE_COUNT_4_BIT
                                     : key.samples == 2 ? VK_SAMPLE_COUNT_2_BIT
                                                        : VK_SAMPLE_COUNT_1_BIT;
  multisample.pSampleMask = &sample_mask;

  auto face = [&](const StencilFace& f) {
    VkStencilOpState s{};
    s.failOp = VkStencilOp(f.fail);
    s.passOp = VkStencilOp(f.pass);
    s.depthFailOp = VkStencilOp(f.depth_fail);
    s.compareOp = VkCompareOp(f.compare);
    s.compareMask = state.stencil_compare_mask;
    s.writeMask = state.stencil_write_mask;
    s.reference = 0;  // dynamic
    return s;
  };
  VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
  depth.depthTestEnable = state.depth_test ? VK_TRUE : VK_FALSE;
  depth.depthWriteEnable = state.depth_write ? VK_TRUE : VK_FALSE;
  depth.depthCompareOp = VkCompareOp(state.depth_compare);
  depth.depthBoundsTestEnable = VK_FALSE;
  depth.stencilTestEnable = state.stencil_test ? VK_TRUE : VK_FALSE;
  depth.front = face(state.front);
  depth.back = face(state.back);
  depth.minDepthBounds = 0.0f;
  depth.maxDepthBounds = 1.0f;

  VkPipelineColorBlendAttachmentState attachments[4]{};
  for (uint32_t i = 0; i < state.color_targets; ++i) {
    const BlendTarget& t = state.targets[i];
    VkPipelineColorBlendAttachmentState& a = attachments[i];
    a.blendEnable = t.enable ? VK_TRUE : VK_FALSE;
    a.srcColorBlendFactor = VkBlendFactor(t.src);
    a.dstColorBlendFactor = VkBlendFactor(t.dst);
    a.colorBlendOp = VkBlendOp(t.op);
    a.srcAlphaBlendFactor = VkBlendFactor(t.src_alpha);
    a.dstAlphaBlendFactor = VkBlendFactor(t.dst_alpha);
    a.alphaBlendOp = VkBlendOp(t.op_alpha);
    a.colorWriteMask = VkColorComponentFlags(t.write_mask);
  }
  VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
  blend.logicOpEnable = VK_FALSE;
  blend.logicOp = VK_LOGIC_OP_CLEAR;
  blend.attachmentCount = state.color_targets;
  blend.pAttachments = state.color_targets ? attachments : nullptr;

  const VkDynamicState dynamic_states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_BLEND_CONSTANTS,
                                           VK_DYNAMIC_STATE_STENCIL_REFERENCE, VK_DYNAMIC_STATE_SCISSOR,
                                           VK_DYNAMIC_STATE_DEPTH_BIAS};
  VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
  dynamic.dynamicStateCount = uint32_t(sizeof(dynamic_states) / sizeof(dynamic_states[0]));
  dynamic.pDynamicStates = dynamic_states;

  VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
  info.stageCount = fragment ? 2 : 1;
  info.pStages = stages;
  info.pVertexInputState = &vertex_input;
  info.pInputAssemblyState = &assembly;
  info.pViewportState = &viewport;
  info.pRasterizationState = &raster;
  info.pMultisampleState = &multisample;
  info.pDepthStencilState = &depth;
  info.pColorBlendState = &blend;
  info.pDynamicState = &dynamic;
  info.layout = p.layout->layout;
  info.renderPass = compatible;
  info.subpass = 0;
  VkPipelineCreationFeedback whole{}, each[2]{};
  VkPipelineCreationFeedbackCreateInfo feedback{VK_STRUCTURE_TYPE_PIPELINE_CREATION_FEEDBACK_CREATE_INFO};
  feedback.pPipelineCreationFeedback = &whole;
  feedback.pipelineStageCreationFeedbackCount = info.stageCount;
  feedback.pPipelineStageCreationFeedbacks = each;
  if (feedback_ && hit) info.pNext = &feedback;
  constexpr uint64_t kQuickNs = 20'000'000;
  // One that the driver found costs up to 8 million, one that it made 100 million and more (docs/r2d/platform.md, "Speed").
  constexpr uint64_t kFoundCycles = 20'000'000;
  const uint64_t cycles = backend::thread_cycles();
  const auto start = std::chrono::steady_clock::now();
  if (hand_) hand_->in_driver.store(true, std::memory_order_relaxed);
  const VkResult result = device_->direct().vkCreateGraphicsPipelines(device_->handle, cache, 1, &info, nullptr, made);
  if (hand_) hand_->in_driver.store(false, std::memory_order_relaxed);
  const uint64_t took = uint64_t(
      std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count());
  const bool found = result == VK_SUCCESS && backend::thread_cycles() - cycles < kFoundCycles;
  create_ns_ += took;
  found_ += found;
  device_->direct().vkDestroyShaderModule(device_->handle, vertex, nullptr);
  if (result == VK_SUCCESS && device_->instance->debug_utils) {
    char name[80];
    std::snprintf(name, sizeof(name), "VS %016llX PS %016llX%s", (unsigned long long)p.vertex->key.hash,
                  (unsigned long long)(p.pixel ? p.pixel->key.hash : 0), p.pixel && p.pixel->variant ? ", its twin" : "");
    device_->name(VK_OBJECT_TYPE_PIPELINE, uint64_t(*made), name);
  }
  if (result != VK_SUCCESS) {
    ++failed_;
  } else if (took < kQuickNs) {
    ++quick_;
  } else {
    ++slow_;
    slow_ns_ += took;
    for (uint64_t most = slowest_ns_.load(); most < took && !slowest_ns_.compare_exchange_weak(most, took);) {
    }
  }
  if (hit) {
    *hit = cache ? (whole.flags & VK_PIPELINE_CREATION_FEEDBACK_VALID_BIT) &&
                       (whole.flags & VK_PIPELINE_CREATION_FEEDBACK_APPLICATION_PIPELINE_CACHE_HIT_BIT)
                 : found;
  }
  return result;
}

VkResult Pipelines::create_own(const Key& key, const Pipeline& p, VkRenderPass compatible, VkPipelineCache cache,
                               VkPipeline* made, bool* hit) {
  if (!p.pixel) return create_pipeline(key, p, p.fragment, compatible, cache, made, hit);  // T-0264: a feature's module
  VkShaderModule fragment = VK_NULL_HANDLE;
  VkResult result = make_module(*p.pixel, &fragment);
  if (result != VK_SUCCESS) return result;
  result = create_pipeline(key, p, fragment, compatible, cache, made, hit);
  device_->direct().vkDestroyShaderModule(device_->handle, fragment, nullptr);
  return result;
}

void Pipelines::build(const Key& key, Pipeline& p, VkRenderPass compatible, VkPipelineCache cache, bool* hit) {
  const Shader& vertex = *p.vertex;
  const Shader* pixel = p.pixel;
  VkPipeline made = VK_NULL_HANDLE;
  p.result = create_own(key, p, compatible, cache, &made, hit);
  if (p.result != VK_SUCCESS) {
    backend::log(2, "draw: a pipeline could not be made (%s): vertex shader %016llX, variant %u, pixel shader %016llX, "
                 "variant %u",
                 backend::result_name(p.result), (unsigned long long)vertex.key.hash, vertex.variant,
                 (unsigned long long)(pixel ? pixel->key.hash : 0), pixel ? pixel->variant : 0);
    p.status.store(2, std::memory_order_release);
    return;
  }
  p.pipeline = made;
  p.status.store(1, std::memory_order_release);
}

Pipelines::Made Pipelines::made() const {
  return {quick_.load(), slow_.load(), failed_.load(), found_.load(), double(slow_ns_.load()) / 1e6,
          double(slowest_ns_.load()) / 1e6};
}

}  // namespace bf::render::draw
