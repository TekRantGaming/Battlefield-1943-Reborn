// The pipelines of the native draw (task T-0041, item 3 of docs/renderer-draw.md "What is left"): the descriptor
// set layouts and pipeline layouts of the translated shaders, their shader modules, and a Vulkan pipeline for each
// state a draw needs, on our backend. Nothing of the game, ReXGlue, NativeXRenderer or DiligentCore is used.
//
// The layouts are the ones the SDK's own Vulkan backend makes for these shaders (VulkanCommandProcessor: the shared
// memory set, the constants set of five uniform buffers (dynamic ones here, see constant_buffers.h), a texture set
// for each stage keyed by its numbers of images and samplers, and a pipeline layout keyed by the four numbers). The
// SPIR-V needs no change: its sets and bindings are the translator's (shader_info.h).
//
// The pipeline from a draw's state is the one NativeXRenderer gets from DiligentCore today (its PipelineCache::Get
// in pipelines.cpp, and DiligentCore's PipelineStateVkImpl and VulkanTypeConversions): no vertex input; primitive
// restart on for strips only; one viewport and one scissor, both dynamic; the blend constants and the stencil
// reference dynamic; the depth bias on when its constant or slope is not zero, with no clamp; no depth bounds test;
// all samples in the mask, no alpha to coverage; no logic operation; one blend attachment for each color slot up
// to the last one drawn.
//
// Pipelines are made when first asked for: on the calling thread, or with worker threads as NativeXRenderer does
// (its D28: DiligentCore compiles on a thread pool, and a draw whose pipeline is still compiling is skipped). The
// game's pipelines take about 350 ms each to compile on this PC's driver when it has not seen them (VERIFIED, the
// test), so the game needs the workers. A VkPipelineCache lets the driver keep what it compiled.
//
// Threads: the calls belong to one thread at a time; the workers only create pipelines.
//
// The depth bias is dynamic (vkCmdSetDepthBias), the only state of a draw here that is not NativeXRenderer's: its slope
// grows with the render scale, so the same draw at another scale, or a shadow map at its own, asked for another
// pipeline. Of the 3,061 pipelines of Reborn's list that a run without MSAA needs, 1,976 are left (VERIFIED, 22 Dec
// 2026). Pipeline::depth_bias says that a draw has to set it.
//
// The pipelines a run will need are known before its draws (shaders/shader_store.h, shaders/matched_list.h). prepare gives
// them a turn (Turn), and the workers make them when no draw asks for a pipeline: a draw's own goes ahead of them, also
// when it is one of theirs. The twins of matched_pipelines.h and the program's own effects (backend/pool.h) are made by the
// same workers, so there are never more threads at it than the PC has processors. The order of all of it is in work().
// The driver's results are kept on disk between the runs (load_cache, cache_data).
//
// Task T-0245 (NativeXRenderer 0.4.8.7): stop cancels the compiles still queued at the quit (N14), and
// compile_threads gives the number of workers by D135, D257 and D262 (N16, N17).
//
// Task T-0264: the pipelines of a draw drawn again with a feature's own fragment module in place of the game's pixel
// shader (NativeXRenderer's KeepSkinDraw, host_draw.h DrawOver). The vertex shader, its layout of sets 0 to 2, the
// state and the topology are the draw's; set 3 is the feature's set layout; the render pass has one color slot, the
// depth slot, or both. They have a cache of their own, keyed by the draw's key, the module and the set layout.
//
// The variants (0.4.8.12): shaders a feature makes from a translation (shaders/variants.h: the object motion's vertex
// shaders, an explosion as snow, the grass tinted). They are kept with the shader they were made from, by a number of
// the feature's, and are drawn with like any other.
//
// The SPIR-V of the shaders (24 December 2026): the 1,533 translations of Reborn's list are 137 MB, and a driver keeps a
// copy of each for as long as its module lives. Nothing of that is needed once the pipelines are made. So a module is made
// for the pipeline that needs it and goes with that call, and the words themselves go once nobody asked for them for a
// while (drop_words): the translator makes them again in half a millisecond, on the thread that wants them.
#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

#include "../../backend/backend.h"
#include "../../backend/pool.h"
#include "../../shaders/prepared_set.h"
#include "pipeline_state.h"
#include "primitives.h"
#include "shader_info.h"

namespace bf::render::draw {

// The numbers of the variants in use (Pipelines::variant), so that no two features take the same.
enum : uint32_t {
  kVariantMotion = 1,   // vertex: MakeMotionVertexShader (temporal)
  kVariantSnow = 2,     // pixel: MakeSnowPixelShader (Christmas)
  kVariantTint = 32,    // pixel: MakeTintPixelShader, 32 and the fetch constant, 32 to 63 (grass)
  kVariantFeature = 64,  // from here on: any feature's, one block of 64 each, written down in docs/r2d/core.md
  kVariantWater = 64     // pixel: MakeWaterPixelShader (the foam on the sea under clouds)
};

// The host topology of a host primitive type (NativeXRenderer's DrawInternal). False for a type it does not draw.
bool host_topology(Primitive host_type, VkPrimitiveTopology& out);
// DiligentCore turns primitive restart on for strips, whatever the draw.
bool restart_enabled(VkPrimitiveTopology topology);

// What the number of compile threads depends on (compile_threads).
struct ThreadFacts {
  uint32_t processors = 1;        // the processors this process may run on (its affinity)
  uint32_t hardware = 1;          // the machine's hardware threads
  uint64_t available_memory = 0;  // the memory the machine could give now without swapping; 0 when unknown
  bool integrated_gpu = false;    // the device draws on an integrated GPU
  bool battery = false;           // the system runs on a battery of its own (not a mouse's or a controller's)
};
// NativeXRenderer's CompileThreadLimit (D262): the hardware threads, and one for each 512 MB available beyond 1 GB,
// at least 1. The hardware threads when the memory is unknown.
uint32_t compile_thread_limit(const ThreadFacts& facts);
// NativeXRenderer's count of compile threads (D135, D257, D262). `wanted`: native_x_renderer_compile_threads (0 the
// automatic count, the processors less two from 4 to 16; below 0 the limit; above 0 that many). `apu_cap`:
// native_x_renderer_compile_threads_apu (6; 0 no cap), used for the automatic count on an integrated GPU with a
// battery. Never more than compile_thread_limit.
uint32_t compile_threads(int32_t wanted, int32_t apu_cap, const ThreadFacts& facts);
inline constexpr int32_t kCompileThreadsApu = 6;
// The facts of this machine now, and of `device`'s GPU.
ThreadFacts this_machine(const backend::Device& device);

// When the workers make what no draw waits for.
enum class Turn : uint8_t {
  kPage,    // what the menu is drawn with: the shader page of a first start waits for it
  kLevel,   // what the maps are drawn with: a join waits for it
  kDriver,  // made once and given back, so that the driver has it in its store when a draw asks after all (driver_keeps)
  kAsked    // not before a draw asks
};
inline constexpr size_t kTurns = 3;  // those that the workers come to by themselves

class Pipelines {
 public:
  Pipelines() = default;
  Pipelines(const Pipelines&) = delete;
  Pipelines& operator=(const Pipelines&) = delete;
  ~Pipelines() { destroy(); }

  // `threads`: worker threads that create the pipelines; 0 creates them in `get`.
  // `memory_parts`: the storage buffers of the guest memory binding (1, 2 or 4; geometry.h, N07).
  bool create(backend::Device& device, std::string* error, uint32_t threads = 0, uint32_t memory_parts = 1);
  // The GPU must be done with every pipeline. Stops the workers first (stop).
  void destroy();
  // N14: the compiles still queued are cancelled (their pipelines fail with VK_INCOMPLETE, kept as failed), the
  // ones running finish, and the workers end. Later pipelines are made on the calling thread. For the quit.
  void stop();
  uint32_t cancelled() const { return cancelled_; }  // compiles stop cancelled
  uint32_t threads() const { return uint32_t(workers_.size()); }

  // The SPIR-V of a shader. Whoever has them keeps them.
  struct Spirv {
    std::vector<uint8_t> bytes;
    const uint32_t* data() const { return reinterpret_cast<const uint32_t*>(bytes.data()); }
    size_t size() const { return bytes.size() / 4; }  // in words
  };
  using Words = std::shared_ptr<const Spirv>;
  // A translated shader and what it binds.
  struct Shader {
    bf_shaders::TranslationKey key;
    ShaderInfo info;
    uint32_t index = 0;    // its place in the cache, part of the pipeline key
    uint32_t variant = 0;  // 0: the translation itself; else the number of the variant (add_variant)
    uint32_t length = 0;   // of its SPIR-V, in words
    uint32_t asks = 0;     // of a pixel shader: what a twin could know of a draw beside its textures (DrawFactsAsked)
    std::vector<uint8_t> reads;  // for that, the components of its constants that have to be small
    uint64_t content = 0;  // the SPIR-V's hash
    bool good = false;     // it could be read
   private:
    friend class Pipelines;
    // Under words_lock_: the words while they are kept, and when they were asked for last.
    mutable Words words;
    mutable std::chrono::steady_clock::time_point asked{};
  };
  // The shader of a translation when it was asked for before. `known`: it was; then null is one that failed.
  const Shader* find_shader(const bf_shaders::TranslationKey& key, bool* known) const;
  // The shader of a translation, made on first use from its SPIR-V. nullptr when that cannot be read; a key that failed
  // stays failed. `error` gets the reason the first time.
  const Shader* shader(const bf_shaders::TranslationKey& key, std::vector<uint8_t>&& spirv, std::string* error = nullptr);
  const Shader* shader(const bf_shaders::TranslationKey& key, const uint8_t* spirv, size_t bytes,
                       std::string* error = nullptr) {
    return shader(key, spirv ? std::vector<uint8_t>(spirv, spirv + bytes) : std::vector<uint8_t>(), error);
  }

  // The words of a shader, made again when they went. On any thread. Null when that fails.
  Words words(const Shader& shader) const;
  // What makes the SPIR-V of a translation again, on any thread, and the same each time: without it all words stay. A
  // variant's stay always. After `create`.
  using WordsSource = std::function<bool(const bf_shaders::TranslationKey&, std::vector<uint8_t>&)>;
  void set_words_source(WordsSource source) { words_source_ = std::move(source); }
  // Lets the words go that nobody asked for in the last `seconds`.
  void drop_words(double seconds);
  // For the log: what the words that are there take, and how many were made again.
  struct WordsHeld {
    uint32_t shaders = 0, again = 0;
    uint64_t bytes = 0;
  };
  WordsHeld words_held() const;

  // The variant `id` (not 0) of a translation, null when there is none. `known`: it was added before, so a null is
  // one that cannot be made and is not to be tried again.
  const Shader* variant(const Shader& base, uint32_t id, bool* known = nullptr) const;
  // Adds the variant: `words` made from the base's (HostDraws::words gives those), of the same stage. No words (the change
  // does not fit the shader) or some that cannot be read: kept as known, and null.
  const Shader* add_variant(const Shader& base, uint32_t id, const uint32_t* words, size_t count,
                            std::string* error = nullptr);

  struct Layout {
    // Made with the first pipeline that has it, by the worker that makes that one (make_layout), and there from then on:
    // vkCreatePipelineLayout waits while NVIDIA's driver writes what it compiled to the disk, for 34 s on a slow one, and
    // the thread that draws must not.
    mutable VkPipelineLayout layout = VK_NULL_HANDLE;
    VkDescriptorSetLayout sets[kSetCount] = {};
    uint32_t textures_vertex = 0, samplers_vertex = 0, textures_pixel = 0, samplers_pixel = 0;
    bool push = false;  // get_over's: with kOverPushBytes of push constants for the fragment module
  };
  static constexpr uint32_t kOverPushBytes = 64;
  // The pipeline layout of a pair of shaders (`pixel` may be null). nullptr when Vulkan fails.
  const Layout* layout(const ShaderInfo& vertex, const ShaderInfo* pixel);
  // Vulkan's layout, made when no pipeline has it yet. For any thread.
  VkResult make_layout(const Layout& of) const;
  VkDescriptorSetLayout shared_memory_layout() const { return shared_memory_; }
  VkDescriptorSetLayout constants_layout() const { return constants_; }
  VkDescriptorSetLayout empty_layout() const { return empty_; }  // of a stage's textures when it has none

  // Why a pipeline is not there.
  enum class Refusal : uint8_t {
    kNone,
    kStage,       // a shader of the wrong stage
    kTargets,     // the formats do not hold the targets the state draws into
    kTopology,    // a host primitive type the host does not draw
    kLayout,      // the pipeline layout could not be made
    kCreate,      // vkCreateGraphicsPipelines failed (now or before)
    kMemoryWrite, // a shader writes guest memory and the device cannot in that stage
    kCompiling,   // a worker is still creating it: the draw is skipped, as NativeXRenderer skips it
  };

  struct Key;
  struct Pipeline {
    VkPipeline pipeline = VK_NULL_HANDLE;
    const Layout* layout = nullptr;
    const Shader* vertex = nullptr;
    const Shader* pixel = nullptr;
    VkShaderModule fragment = VK_NULL_HANDLE;  // T-0264: a feature's fragment module in place of `pixel`
    VkPrimitiveTopology topology = VK_PRIMITIVE_TOPOLOGY_MAX_ENUM;
    bool restart = false;
    bool depth_bias = false;  // the draw gives its depth bias (vkCmdSetDepthBias)
    VkResult result = VK_SUCCESS;
    std::atomic<uint8_t> status{0};  // 0 waiting for a worker, 1 made, 2 failed
    bool made() const { return status.load(std::memory_order_acquire) == 1; }
    std::atomic<bool> later{false};  // one of `prepare`: not made, and no draw asked for it yet
    Turn turn = Turn::kAsked;        // of those. This and the next two under the lock.
    bool in_hand = false;            // a worker makes it for the driver's store now
    bool wanted = false;             // and a draw asked for it meanwhile: it stays
    bool stored = false;             // the driver has it in its store
    std::chrono::steady_clock::time_point asked{};  // when a draw or a feature asked for it (standing)
    const Key* key = nullptr;        // and what it was made for: null for one of get_over
    VkRenderPass compatible = VK_NULL_HANDLE;
    // For matched_pipelines.h alone: that draws are drawn with it as it is was noted, and where last.
    mutable bool as_it_is = false;
    mutable uint32_t used = 0;
  };

  // The pipeline of a draw. `formats`: the formats of the four color slots and the depth slot of its render pass
  // (VK_FORMAT_UNDEFINED where none): slots past the last drawn color are none, and the depth slot is set only when
  // the state binds depth. `compatible`: a render pass of those formats (Targets::pass gives it). nullptr, with the
  // reason, when there is none; a pipeline whose creation failed stays failed. With workers, a new pipeline is
  // nullptr (kCompiling) until a worker made it. `compatible` must live until then (Targets keeps its passes).
  // `samples`: the render pass's (host MSAA, task T-0222: 2 or 4 for the twins), rasterized with that many samples, all
  // in the mask, no alpha to coverage and no sample shading, as DiligentCore makes NativeXRenderer's.
  const Pipeline* get(const FixedState& state, const VkFormat formats[5], VkPrimitiveTopology topology,
                      const Shader& vertex, const Shader* pixel, VkRenderPass compatible, Refusal* refusal = nullptr,
                      uint32_t samples = 1);
  // The same whether it is made or not, for a draw that may do without it (matched_pipelines.h): one of `prepare` stays
  // where it is in the queue, a new one goes to the workers. nullptr, with the reason, when there can be none.
  const Pipeline* look(const FixedState& state, const VkFormat formats[5], VkPrimitiveTopology topology,
                       const Shader& vertex, const Shader* pixel, VkRenderPass compatible, Refusal* refusal = nullptr,
                       uint32_t samples = 1);
  // A draw cannot do without this one: it goes ahead of those that only `prepare` asked for.
  void hurry(const Pipeline& asked);
  // The pipeline when it is made, else nullptr with the reason.
  static const Pipeline* answer(const Pipeline& p, Refusal* refusal);

  // The same pipeline with another fragment module that binds what the pixel shader does (matched_pipelines.h), for the
  // caller to destroy. On any thread, for a pipeline of `get`, `look` or `prepare`, made or not. Null when it cannot be
  // made or the driver refuses it.
  VkPipeline make_like(const Pipeline& like, VkShaderModule fragment, bool* hit = nullptr);

  // Whether the driver refused a pipeline that failed: it will again. Not so one that stop cancelled or one whose memory
  // or device was gone.
  static bool refused_by_driver(const Pipeline& p);
  // NativeXRenderer's D101, D128 and D266: waits up to `ms` for a pipeline that get answered kCompiling for, which goes
  // to the head of the workers' queue. nullptr, with the reason, when it is not made by then or it failed. `waited_ms`
  // gets how long the wait took. The wait ends too once `enough` says so, which is asked again after each pipeline that
  // is made and after each `tell_waiting`.
  const Pipeline* wait_for(const Pipeline& asked, double ms, Refusal* refusal, double* waited_ms,
                           const std::function<bool()>& enough = {});
  void tell_waiting();

  // A pipeline that a draw to come will ask for: made in its turn, when no draw waits for another. nullptr when it is
  // known already or refused; its `status` says when it is made. Without workers it is made now, but for the last two
  // turns.
  const Pipeline* prepare(const FixedState& state, const VkFormat formats[5], VkPrimitiveTopology topology,
                          const Shader& vertex, const Shader* pixel, VkRenderPass compatible, uint32_t samples = 1,
                          Turn turn = Turn::kPage);
  // Which matches need what stands in Turn::kLevel (../../shaders/matched_list.h).
  struct Need {
    uint8_t maps;   // the maps that are drawn with it (MapBit), for set_map
    uint8_t first;  // of these the ones whose first pictures are
    bool stored;    // the driver has it in its store: it rests until its map comes
    bool last;      // no draw of the game needs it, a feature does: after the rest of its map, and no join waits for it
  };
  // What becomes of something that a worker makes.
  enum class Make : uint8_t {
    kKeep,   // it stays
    kStore,  // it goes into the driver's store (driver_keeps) and rests, so nothing of it is in the memory
    kLetGo,  // it was made and kept, and no draw to come needs it: it rests from now on. Nothing is made
  };
  // Gives one of turn kAsked another turn.
  void give_turn(const Pipeline& prepared, Turn turn, Need need = {});
  // How far a turn is. `cached`: those the cache of load_cache had, as the driver says (`hits_known`: it does say), or
  // without a cache those that came as quickly as if the driver had them.
  struct Prepared {
    uint32_t asked = 0, made = 0, failed = 0, cached = 0;
    bool hits_known = false;
    bool finished() const { return made + failed == asked; }
  };
  Prepared prepared(Turn turn = Turn::kPage) const;
  // Whether the driver keeps what it made in a store of its own on the disk and finds it there. NVIDIA's does. Of any other
  // nobody has measured it, so those of Turn::kDriver are kept made.
  bool driver_keeps() const { return driver_keeps_; }
  void set_driver_keeps(bool on) { driver_keeps_ = on; }  // for a test
  // Off: what every map is drawn with stays in the memory (BF_RENDER_MAPS_REST=0).
  void set_maps_rest(bool on) { maps_rest_ = on; }
  // For a test: at most so many workers make what other maps are drawn with while a match loads or is played, never more
  // than a quarter of the processors (BF_RENDER_MAPS_IN_PLAY).
  void set_maps_in_play(uint32_t workers) { maps_in_play_ = workers; }
  // For a test: `give_turn` gives none from now on, so that each is made when a draw asks for it.
  void hold_prepared(bool on) { held_ = on; }

  // Other work for the workers, in a turn or, with `now`, ahead of all turns since a draw waits for it. `owner` is for
  // `drop`. Without workers it is done at once.
  void add(Turn turn, const void* owner, std::function<void()> work, bool now = false, Need need = {});
  // The same for what a map is drawn with (Turn::kLevel), and it can rest: `work` makes it for the driver's store alone
  // while its map is not the next one, makes it again from there when its map comes, a millisecond for each, and lets go of
  // it when another map comes. A map needs a quarter to two thirds of them all, and each takes about 0.6 MB of memory. A
  // pipeline of give_turn rests too until its map comes, and stays from then on.
  void add_of_map(const void* owner, std::function<void(Make)> work, Need need);
  // The map that is loaded next: of Turn::kLevel its own go ahead of the others, those of its first pictures before all.
  // What only the map before needed is let go of. 0: nobody knows. On the thread of `get`.
  void set_map(uint8_t map);
  // The driver's store is not the one that Need::stored was said of: what rests is made for it.
  void store_is_new();
  size_t resting() const;
  // Whether the driver has a pipeline of `prepare` in its store by now.
  bool stored(const Pipeline& prepared) const;
  // By what the driver knows its programs from those of another version of the translator.
  static uint64_t content(const Pipeline& p) {
    return (p.vertex ? p.vertex->content : 0) * 0x9E3779B97F4A7C15ull ^ (p.pixel ? p.pixel->content : 0);
  }
  // How many of those of its first pictures are still to be made, with what a match asks of the effects.
  uint32_t first_left() const;
  // How long the workers still need until everything is made that a match on it needs, in ms, by what they needed for
  // each until now.
  double map_left_ms() const;
  // Takes back what an owner's work is not begun, and waits for the end of what is.
  void drop(const void* owner);
  // Whether all turns up to this one are done, with the owners' work and that of the effects that goes before it.
  bool through(Turn turn) const;
  // The pipelines that draws asked for and `prepare` did not know, for the list of the next start, once each: those a
  // worker is done with are taken out, `failed` those the driver refused. Kept from set_keep_new on. A variant's is not
  // among them: a list names translations only.
  struct Asked {
    FixedState state;  // as the draw gave it, with the values of its depth bias
    VkFormat formats[5];
    VkPrimitiveTopology topology;
    uint32_t samples;
    bf_shaders::TranslationKey vertex, pixel;  // pixel.hash 0: none
  };
  void set_keep_new(bool on) { keep_new_ = on; }
  void take_new(std::vector<Asked>& made, std::vector<Asked>& failed);
  bool has_new() const { return !new_.empty(); }
  uint32_t new_count() const { return new_count_; }  // that draws began, of any kind
  // The pipelines that were ready later than kSlowMs after a draw asked for them, since the last call and kSlowKept at
  // most, for the log (NativeXRenderer's diag.cpp, NotePipelineReady).
  struct Slow {
    uint64_t vertex = 0, pixel = 0;  // the hashes of the shaders, 0: none
    double ms = 0.0;                 // the wait behind others is in it
  };
  static constexpr double kSlowMs = 50.0;
  static constexpr size_t kSlowKept = 32;
  void take_slow(std::vector<Slow>& out);
  // The pipelines that stand for longer than `ms` now, for the log: Slow names one only once it is there.
  struct Standing {
    uint64_t vertex = 0, pixel = 0;  // as in Slow
    double asked_ms = -1.0;          // since a draw asked for it, -1: none did as far as is known
    double held_ms = -1.0;           // since a worker has it, -1: it waits for one
    double ran_ms = -1.0;            // what that worker's thread got of the processors meanwhile, -1: not known
    bool in_driver = false;          // the driver has the worker's thread
  };
  std::vector<Standing> standing(double ms) const;
  // Windows gives a thread below normal a processor every few seconds alone when others want all of them. A draw that
  // waits raises the workers (wait_for), a feature does not wait: a worker whose pipeline was asked for more than
  // kLateMs ago stands with the game's threads until it is through. Every few frames.
  static constexpr double kLateMs = 100.0;
  void help_late();

  // Vulkan's pipeline cache from an earlier run (cache_data), instead of the empty one of create. Before the first
  // pipeline. False when the driver does not take it (the empty one stays).
  bool load_cache(const std::vector<uint8_t>& data);
  // What the cache holds now, for the disk. Empty on failure. On any thread.
  std::vector<uint8_t> cache_data() const;
  // Lets the cache go (NativeXRenderer's D173: it holds every pipeline of the list a second time, 180 MB for 3,061 on
  // this PC, and the drivers keep caches of their own). An empty one takes its place, or `none`: then the pipelines are
  // made without one, and cache_data gives what an empty one has, which says whose card and driver it is.
  void release_cache(bool none = false);

  // The workers below the game's threads (NativeXRenderer's D135: once the list is made), or with other programs' while
  // it is made. While a draw waits (wait_for) they stand with the game's threads.
  void set_low_priority(bool low);
  // What the player is at, for how much of the PC the workers take of what no draw waits for. In the menu all of it. While
  // a level loads what that match needs may have all, and the other maps' a quarter of the processors. In a match a
  // quarter for both. The rest is made in the menu alone: no match needs it, and the driver writes each result to the disk
  // under a lock that the thread that draws can meet: 0.8 s once, on a busy disk (docs/r2d/platform.md, "Speed").
  enum class Scene : uint8_t { kMenu, kLoading, kPlay };
  void set_scene(Scene scene);
  // The map of set_map when the player last began to stand in one, 0 outside a match. It stays while the next is named.
  uint8_t played() const;

  // Task T-0264: the pipeline of a draw drawn again with a feature's fragment module (`fragment`, entry point "main")
  // in place of its pixel shader, into one color attachment of `color` and a depth attachment of `depth` (one of them
  // may be VK_FORMAT_UNDEFINED: no such attachment), with `set3` (the feature's set layout) at kSetTexturesPixel and
  // kOverPushBytes of push constants for the module. `state` must say the targets there are (over_state gives one of
  // each). `compatible`: a render pass of those formats and of `samples` samples (1, 2 or 4). The rest as `get`: the refusals, the workers, a failed
  // pipeline stays failed. The module and the set layout must live until drop_over or destroy.
  const Pipeline* get_over(const FixedState& state, VkFormat color, VkFormat depth, VkPrimitiveTopology topology,
                           const Shader& vertex, VkShaderModule fragment, VkDescriptorSetLayout set3,
                           VkRenderPass compatible, Refusal* refusal = nullptr, uint32_t samples = 1);
  // The pipeline layout of those pipelines: sets 0 to 2 as `layout(vertex, nullptr)`, set 3 `set3`.
  const Layout* over_layout(const ShaderInfo& vertex, VkDescriptorSetLayout set3);
  // Destroys the pipelines made with `fragment` and the layouts made with `set3` (either may be null: none), after
  // the workers finished what they were asked. The GPU must be done with them. Before the feature destroys its
  // module or its set layout.
  void drop_over(VkShaderModule fragment, VkDescriptorSetLayout set3);
  size_t over_count() const { return overs_.size(); }

  // Waits until the workers made every pipeline that a draw asked for, or also those of `prepare`.
  void wait_idle(bool prepared = false);

  size_t pipeline_count() const { return pipelines_.size(); }
  const Pipeline* made_as(VkPipeline handle) const;  // for the tools, slow; nullptr when it is no draw's of the game
  size_t shader_count() const { return shaders_.size(); }
  size_t layout_count() const { return layouts_.size(); }
  VkPipelineCache cache() const { return cache_.get(); }
  uint64_t create_ns() const { return create_ns_.load(); }  // time spent in vkCreateGraphicsPipelines, all threads
  // The pipelines made so far, on any thread. Quick: within 20 ms, most likely from a cache (NativeXRenderer's
  // kQuickPipelineMs); slow: compiled, with the time of them all and the longest. Found: the driver had it, by the work of
  // the thread, whatever the disk or the other programs did to the time.
  struct Made {
    uint64_t quick = 0, slow = 0, failed = 0, found = 0;
    double slow_ms = 0.0, slowest_ms = 0.0;
  };
  Made made() const;

  // The key of a pipeline, plain bytes, hashed and compared as memory. The state's depth bias is 1 and 0 for one that is
  // on (its values are dynamic), 0 and 0 for none.
  struct Key {
    FixedState state;
    uint32_t formats[5];
    uint32_t vertex, pixel;  // Shader::index; UINT32_MAX for no pixel shader
    uint8_t topology, samples, padding[2];
    bool operator==(const Key& o) const;
  };
  static_assert(sizeof(Key) == 96, "Key has no implicit padding");
  struct KeyHash {
    size_t operator()(const Key& key) const;
  };
  // The key of a pipeline of get_over: the draw's key (with no pixel shader) and the feature's handles.
  struct OverKey {
    Key key;
    uint64_t fragment, set3;
    bool operator==(const OverKey& o) const;
  };
  static_assert(sizeof(OverKey) == 112, "OverKey has no implicit padding");
  struct OverKeyHash {
    size_t operator()(const OverKey& key) const;
  };

 private:
  VkDescriptorSetLayout texture_layout(bool vertex, uint32_t textures, uint32_t samplers);
  // What get and get_over check before the key: the stages, the targets and the topology. False with the refusal.
  static bool admit(const FixedState& state, const VkFormat formats[5], VkPrimitiveTopology topology,
                    const Shader& vertex, const Shader* pixel, Refusal* refusal);
  // A new pipeline whose fields and layout are set: failed, queued for a worker, or made here.
  void launch(const Key& key, Pipeline& p, VkRenderPass compatible);
  // Whether it can be made at all. Else it is a failed one from now on.
  bool can_be_made(const Key& key, Pipeline& p, VkRenderPass compatible);
  // The pipeline of `key`, new when there is none.
  Pipeline& entry(const Key& key, const Shader& vertex, const Shader* pixel, VkPrimitiveTopology topology, bool& fresh);
  // Why a pipeline cannot be made on this card: VK_SUCCESS when it can.
  VkResult hindrance(const Pipeline& p) const;
  // Creates the pipeline of `key` into `p`, on any thread. `hit`: whether the cache had it, when the driver says so.
  void build(const Key& key, Pipeline& p, VkRenderPass compatible, VkPipelineCache cache, bool* hit = nullptr);
  VkResult create_pipeline(const Key& key, const Pipeline& p, VkShaderModule fragment, VkRenderPass compatible,
                           VkPipelineCache cache, VkPipeline* made, bool* hit);
  // The same with the pipeline's own fragment module: its pixel shader's, made for this call, or a feature's.
  VkResult create_own(const Key& key, const Pipeline& p, VkRenderPass compatible, VkPipelineCache cache,
                      VkPipeline* made, bool* hit);
  // A module of the shader's words, for the caller to destroy.
  VkResult make_module(const Shader& s, VkShaderModule* module) const;
  void make_prepared(Pipeline& p, Make make);
  void make_for_driver(Pipeline& p);
  void work(uint32_t which);
  int worker_priority() const;  // under lock_
  void apply_priority();        // under lock_
  struct Job {
    Key key;
    Pipeline* pipeline;
    VkRenderPass compatible;
    std::chrono::steady_clock::time_point asked{};
  };
  std::vector<Slow> slow_list_;  // take_slow; under lock_
  // What stands in a turn: a pipeline of `prepare`, or an owner's work.
  struct Task {
    const void* owner = nullptr;
    Pipeline* pipeline = nullptr;
    std::function<void(Make)> work;
    Need need;
    bool rests = false;  // it can (Make)
  };
  Task run(std::unique_lock<std::mutex>& hold, std::deque<Task>& queue, Make make);
  std::deque<Task>& queue_of(Turn turn, Need need) {
    if (turn != Turn::kLevel) return turns_[size_t(turn)];
    if (need.maps & map_) return of_map_[need.last ? 2 : !(need.first & map_)];
    return need.stored && maps_rest() ? resting_ : turns_[size_t(turn)];
  }
  bool maps_rest() const { return maps_rest_ && driver_keeps_; }
  uint32_t effects_left(backend::Pool::Turn turn) const;  // under lock_

  backend::Device* device_ = nullptr;
  // The driver's results. Whoever calls the driver with them holds them meanwhile, so one that load_cache or
  // release_cache replaces goes with the last of those calls. (Until 24 December 2026 load_cache destroyed the empty one
  // at once, while the workers made the effects' pipelines with it, and the program died in the driver at its start.)
  using Cache = std::shared_ptr<std::remove_pointer_t<VkPipelineCache>>;
  Cache new_cache(const std::vector<uint8_t>& data) const;  // null when the driver does not take it
  Cache cache_;  // changed under lock_
  std::vector<uint8_t> no_cache_;  // what cache_data gives without one
  VkDescriptorSetLayout empty_ = VK_NULL_HANDLE;
  VkDescriptorSetLayout shared_memory_ = VK_NULL_HANDLE;
  uint32_t memory_parts_ = 1;
  VkDescriptorSetLayout constants_ = VK_NULL_HANDLE;
  std::unordered_map<uint64_t, VkDescriptorSetLayout> texture_layouts_;  // by stage, images and samplers
  std::map<std::vector<uint32_t>, uint32_t> set_numbers_;  // ShaderInfo::set_number by the stage and what it binds
  std::unordered_map<uint64_t, std::unique_ptr<Layout>> layouts_;        // by the four numbers
  mutable std::mutex layout_lock_;  // make_layout: never taken by the thread that draws, unless it makes pipelines itself
  std::unordered_map<bf_shaders::TranslationKey, std::unique_ptr<Shader>, bf_shaders::TranslationKeyHash> shaders_;
  std::unordered_map<uint64_t, std::unique_ptr<Shader>> variants_;  // by the base's index and the variant's number
  // Reads the shader and keeps the words: `s.good` stays false when it cannot.
  bool take_words(Shader& s, std::vector<uint8_t>&& spirv, std::string* error);
  WordsSource words_source_;
  mutable std::mutex words_lock_;  // held for no longer than a pointer takes
  mutable uint64_t words_bytes_ = 0;
  mutable uint32_t words_count_ = 0, words_again_ = 0;
  std::vector<Shader*> by_index_;
  std::unordered_map<Key, std::unique_ptr<Pipeline>, KeyHash> pipelines_;
  // The pipeline of the last `get`: draws one after another often have the same.
  Key last_key_{};
  Pipeline* last_pipeline_ = nullptr;
  std::vector<std::pair<const Pipeline*, Asked>> new_;
  bool keep_new_ = false;
  uint32_t new_count_ = 0;
  bool feedback_ = false;  // the driver says whether its cache had a pipeline (Vulkan 1.3)
  struct Counts {
    std::atomic<uint32_t> asked{0}, made{0}, failed{0}, cached{0};
  };
  Counts counts_[kTurns + 1];  // of `prepare`, by the turn; the last for what no turn counts
  // T-0264: the layouts of get_over by the vertex shader's numbers and the feature's set layout, and its pipelines.
  struct OverLayoutKey {
    uint64_t numbers, set3;
    bool operator==(const OverLayoutKey& o) const { return numbers == o.numbers && set3 == o.set3; }
  };
  struct OverLayoutKeyHash {
    size_t operator()(const OverLayoutKey& key) const { return size_t(key.numbers * 0x9E3779B97F4A7C15ull ^ key.set3); }
  };
  std::unordered_map<OverLayoutKey, std::unique_ptr<Layout>, OverLayoutKeyHash> over_layouts_;
  std::unordered_map<OverKey, std::unique_ptr<Pipeline>, OverKeyHash> overs_;
  std::atomic<uint64_t> create_ns_{0};
  std::atomic<uint64_t> quick_{0}, slow_{0}, failed_{0}, found_{0}, slow_ns_{0}, slowest_ns_{0};  // made()
  std::vector<std::thread> workers_;
  mutable std::mutex lock_;
  std::condition_variable wake_, idle_, built_;  // built_: a worker made a pipeline
  std::deque<Job> jobs_;
  std::deque<Task> now_;            // of owners, for which a draw waits
  std::deque<Task> turns_[kTurns];  // a pipeline that a draw took since is passed over
  // Of Turn::kLevel: those of the map that is loaded next, its first pictures' in [0], those of Need::last in [2].
  std::deque<Task> of_map_[3];
  std::deque<Task> resting_, kept_;  // of the same turn: in the driver's store alone, and made for a map
  uint8_t map_ = 0;                 // the map that is loaded next
  std::vector<const void*> running_;       // the owners of the work that workers do now
  std::vector<uintptr_t> worker_handles_;  // for the priority (Windows)
  // What each worker makes now (standing). All but `in_driver` under lock_.
  struct Hand {
    const Pipeline* pipeline = nullptr;
    std::chrono::steady_clock::time_point begun{};
    uint64_t thread = 0;     // Windows: its handle. Linux: the clock of its processor time
    double ran_before = 0.0;
    bool helped = false;     // help_late
    std::atomic<bool> in_driver{false};
  };
  std::unique_ptr<Hand[]> hands_;  // one of each of workers_
  static thread_local Hand* hand_;  // of this thread, when it is a worker
  static double ran_ms(uint64_t thread);
  void take_in_hand(const Pipeline* p);  // under lock_; nullptr: it has done it
  uint32_t busy_ = 0;                // workers with a job of a draw's
  uint32_t quiet_ = 0;               // workers with something that no draw waits for
  uint32_t busy_turns_[kTurns] = {};       // of those, by the turn they stand in
  uint32_t busy_map_[3] = {};              // and with one of of_map_
  uint32_t busy_effects_[backend::Pool::kTurns] = {};  // and by the effects'
  double pieces_ms_ = 0;             // what the workers needed for these until now
  uint32_t pieces_ = 0;              // and how many it was for
  uint32_t waiting_ = 0;             // draws that wait for a pipeline now
  uint32_t processors_ = 1;          // of this process
  uint32_t maps_in_play_ = UINT32_MAX;
  Scene scene_ = Scene::kMenu;
  uint8_t played_ = 0;  // see played
  bool low_ = false;
  bool driver_keeps_ = false, maps_rest_ = true;
  bool held_ = false;  // hold_prepared
  bool stop_ = false;
  uint32_t cancelled_ = 0;
};

}  // namespace bf::render::draw
