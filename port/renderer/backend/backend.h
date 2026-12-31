// The Vulkan backend core of our render layer (task T-0153): the instance, the choice of the GPU, the device and
// its queues, memory, buffers and images, upload staging and readback, command pools, submission with host
// points, the window surface and the swap chain.
//
// It holds no draw, format, shader or game sync logic: those are T-0041 to T-0045, which call this interface.
// docs/renderer-backend.md says who calls what. It does not depend on NativeXRenderer, DiligentCore or rexgpu.
//
// Threads: an Instance and a Device are made and destroyed on one thread and then read from any thread. A Queue
// can be used from any thread (it locks itself). An Allocator can be used from any thread (it locks itself).
// A CommandPool, a FrameRing, a Staging ring and a Swapchain belong to one thread at a time.
// None of these objects may be moved or copied once made.
#pragma once

#include "binder.h"
#include "dxgi.h"
#include "vk.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace bf::render::backend {

// ---------------------------------------------------------------------------------------------------------------
// Messages. Level 0 is information, 1 a warning, 2 an error. The default writes to stderr. Reborn's glue points
// it at its own log.

using LogFunction = void (*)(int level, const char* text);
void set_log(LogFunction function);
void log(int level, const char* format, ...)
#if defined(__clang__) || defined(__GNUC__)
    __attribute__((format(printf, 2, 3)))
#endif
    ;

// A readable name of a result, for messages.
const char* result_name(VkResult result);

// ---------------------------------------------------------------------------------------------------------------
// The instance.

struct InstanceConfig {
  const char* application = "Battlefield 1943";
  // The Khronos validation layer, when it is on the PC. Its absence is reported, not an error.
  bool validation = false;
  // VK_EXT_debug_utils: object names, labels, and the messages of the layer. On whenever validation is on.
  bool debug_utils = false;
  // What lies at each address of the card, for a report of a lost one (trail.h). Debug utils carry it.
  bool addresses = false;
  // The window system's surface extensions, when the loader has them.
  bool surfaces = true;
  // The highest Vulkan version asked for. The backend needs 1.1 at least.
  uint32_t max_api = VK_API_VERSION_1_3;
  // A test: the card answers as another one would (pretend.h).
  std::string pretend;
};

class Instance {
 public:
  Instance() = default;
  Instance(const Instance&) = delete;
  Instance& operator=(const Instance&) = delete;
  ~Instance() { destroy(); }

  bool create(const InstanceConfig& config, std::string* error);
  void destroy();

  VkInstance handle = VK_NULL_HANDLE;
  Functions fn;  // the global and instance functions; a Device copies them and adds its own
  uint32_t loader_api = 0;  // what the loader supports
  uint32_t api = 0;         // what was asked for: the lower of the loader's and max_api
  bool validation = false;  // the layer is on
  bool validation_present = false;
  bool debug_utils = false;
  bool surface = false;  // VK_KHR_surface
  bool surface_win32 = false, surface_xcb = false, surface_wayland = false;
  bool surface_capabilities_2 = false;  // VK_KHR_get_surface_capabilities2: what a surface can beside the first list

  // Warnings and errors the layer or the driver sent through the messenger since create.
  bool stays = false;  // the driver keeps a device of it (Device::stays): then the instance goes with the process
  std::atomic<uint32_t> warnings{0};
  std::atomic<uint32_t> errors{0};

 private:
  void* library_ = nullptr;
  VkDebugUtilsMessengerEXT messenger_ = VK_NULL_HANDLE;
};

// ---------------------------------------------------------------------------------------------------------------
// The window surface. The window is the one Reborn makes today (an SDL window): its native handles, as the SDK's
// WindowSDL hands them to its own surfaces (Win32: HINSTANCE and HWND; X11: the xcb connection and window;
// Wayland: wl_display and wl_surface).

enum class WindowKind : uint8_t { kNone, kWin32, kXcb, kWayland };

struct Window {
  WindowKind kind = WindowKind::kNone;
  void* display = nullptr;  // HINSTANCE, xcb_connection_t*, wl_display*
  void* window = nullptr;   // HWND, unused for xcb, wl_surface*
  uint32_t xcb_window = 0;  // the xcb window id
};

class Surface {
 public:
  Surface() = default;
  Surface(const Surface&) = delete;
  Surface& operator=(const Surface&) = delete;
  ~Surface() { destroy(); }

  bool create(Instance& instance, const Window& window, std::string* error);
  // A new one for the same window, after VK_ERROR_SURFACE_LOST_KHR: a surface that is lost stays so. The swap chain on
  // the old one is gone by then.
  bool remake(std::string* error);
  void destroy();
  // What the window looks like now, as far as the system says it without a word to the window itself (Windows alone).
  // For the log, and for who must know whether a picture can be seen at all.
  struct State {
    bool known = false, shown = true, minimized = false, front = false, covered = false;  // covered: at its middle
    bool away = false;  // the screen shows another desktop: the PC is locked, or Windows asks for an administrator
    uint32_t width = 0, height = 0;
    bool there() const { return !known || (shown && !minimized && !away && width && height); }
  };
  State state() const;

  // Windows: a question to the window manager about the window, right before a present, with nothing held. NVIDIA's
  // present (driver 621.47) puts the same question 0.05 ms after it began, and holds a lock meanwhile that every submit,
  // image and pipeline of the program needs. A window manager that another program held up for a second then held up
  // every thread of ours. Asked here first, it holds up the thread that shows alone.
  void ask_window() const;

  VkSurfaceKHR handle = VK_NULL_HANDLE;
  Window window;
  bool asks_window = true;

 private:
  Instance* instance_ = nullptr;
};
// Whether somebody can see this window (a HWND): it is shown, not minimized, and on the desktop that the screen shows. Asks
// nobody but the system. Always true elsewhere.
bool window_is_seen(void* window);
// What Windows says of the PC's screen: 0 off, 1 on, 2 dimmed, -1 nothing yet, and always so on Linux. `ask_for_screen`
// asks for it, once in the program; it may take a moment.
int screen_state();
void ask_for_screen();

// ---------------------------------------------------------------------------------------------------------------
// The choice of the physical device: the rule NativeXRenderer uses today (its device.cpp, D161, through
// DiligentCore's Instance::SelectPhysicalDevice). The cvar vulkan_device names an index in the order of
// vkEnumeratePhysicalDevices; when it is 0 or more, that device is taken if it has a queue family with both
// graphics and compute. Otherwise, and for -1, the first device of the best type among those with such a family:
// discrete, then integrated, then virtual, then any other.
//
// Ours goes on from there. A device that cannot be used (a driver too old, one that makes no device, none for this
// window) is left out, and the next one is tried: an old card beside a new processor's own graphics ended the start.

struct Candidate {
  VkPhysicalDeviceType type = VK_PHYSICAL_DEVICE_TYPE_OTHER;
  bool graphics_and_compute = false;
  bool layered = false;  // Microsoft's Vulkan on top of Direct3D 12, which calls itself the card below it: the last one
};
// The devices in the order in which they are tried, without those that cannot draw at all.
std::vector<int32_t> order_physical_devices(const std::vector<Candidate>& candidates, int32_t wanted);

// ---------------------------------------------------------------------------------------------------------------
// The device and its queues.

// The most samplers that a layout of ours has for one stage: the weather's fog. Vulkan promises 16 only, and a few old
// cards have no more: Device::create says so in the log (docs/r2d/core.md, "What Khronos' checker says").
constexpr uint32_t kMostSamplers = 42;

struct DeviceConfig {
  int32_t index = -1;                // the vulkan_device cvar: -1 automatic
  const Surface* surface = nullptr;  // the surface the swap chain will use: a queue that presents to it, and
                                     // VK_KHR_swapchain
  bool timeline = true;              // timeline semaphores when the device has them; false: host fences only
  bool transfer_queue = true;        // a second queue on a transfer family when the device has one
  bool own_present_queue = true;     // a second queue of the graphics family for the presents, when it has two. A
                                     // present may stand in the driver for seconds, and a queue takes one call at a
                                     // time: on the graphics queue every submit would stand with it
  bool half_precision = false;       // shaderFloat16 when present (NativeXRenderer's half_precision)
  bool pageable_memory = false;      // VK_EXT_pageable_device_local_memory when present
  bool sparse_buffers = true;        // Features::sparse_buffers when the device has all it needs, with NVIDIA's driver
  bool sparse_any = false;           // with every other driver too. AMD's for Windows lost a player's card right behind
                                     // the binds (30 Dec 2026, RX 6700 XT, 26.12.1), and nobody here can try it there
  // With whose driver something is on.
  enum class On : uint8_t { kNone, kAll, kAmd };  // kAmd: AMD's own for Windows, which nobody here has
  On tell_fault = On::kNone;         // a lost device says where it went wrong and what it was at (trail.h), for a report
  On careful = On::kAmd;             // a shader that reads past a picture's edge or from none at all gets zeros, and so
                                     // does one past a buffer's end (VK_EXT_robustness2, robustImageAccess)
  bool bind_wait = true;             // the processor waits for a sparse buffer's memory, and no submit does (binder.h)
  bool robust_buffers = true;        // Features::robust_buffers when the device has it, but for AMD's own for Windows:
  bool robust_any = false;           // there too. With it that driver's compiler has too few registers for the ground's
                                     // shaders and sets the buffers' descriptors aside, 404 of 486; without, none. The
                                     // cards of the RX 6000 series were lost in just these draws (30 Dec 2026)
  VkDeviceSize budget = 0;           // a test: card_memory says that this program may hold no more than this
  uint8_t seen_times = 0;            // 1: Features::present_wait when the device has it. 2: a test, the second form alone
  bool pipelines_later = true;       // fn.vkDestroyPipeline returns at once: a thread gives them back (later.h)
  bool memory_later = true;          // fn.vkFreeMemory too, on another thread
  bool share_pictures = false;       // Features::share_pictures when the device can: split screen alone (../features/split)
  bool libraries = false;  // what the vendors' upscalers want of a device: 16 bit numbers, subgroups of a size,
                           // storage images without a format and the like, as far as it has them
  // More extensions, asked for the card that was chosen. Each is turned on when the card has it.
  std::function<void(VkInstance, VkPhysicalDevice, std::vector<std::string>&)> more_extensions;
  bool pool = true;                  // the pipelines of the effects stay and are made ahead (pool.h)
};

// The features that were turned on. The list and who needs each: docs/renderer-backend.md.
struct Features {
  bool independent_blend = false;  // required
  bool depth_clamp = false;
  bool depth_bias_clamp = false;
  bool fill_mode_non_solid = false;
  bool texture_compression_bc = false;
  bool occlusion_query_precise = false;
  bool sampler_anisotropy = false;
  bool geometry_shader = false;
  bool dual_src_blend = false;
  bool shader_clip_distance = false;
  bool float_preserve_32 = false;  // shaderSignedZeroInfNanPreserveFloat32 (a property, Vulkan 1.2 and later)
  bool float_controls_2 = false;   // VK_KHR_shader_float_controls2: each float operation says what may be done with it
  bool fragment_stores_and_atomics = false;
  bool vertex_pipeline_stores_and_atomics = false;
  bool full_draw_index_uint32 = false;
  bool storage_formats = false;  // shaderStorageImageExtendedFormats: a compute shader may write R8, R16 and the like
  bool timestamps = false;  // timestampComputeAndGraphics (a limit, not a feature)
  bool timeline_semaphore = false;
  bool host_query_reset = false;
  bool shader_float16 = false;
  bool dynamic_rendering = false;   // always: the driver's, or render passes in its place (rendering.h)
  bool rendering_emulated = false;  // the second of these
  bool synchronization2 = false;
  bool sparse_buffers = false;   // a buffer with memory for a part of it alone, zeros elsewhere, on the graphics queue
  bool robust_buffers = false;   // robustBufferAccess: a shader that reads past a buffer's end gets a number, not a crash
  bool memory_priority = false;  // VK_EXT_memory_priority: what stays on a full card (memory.cpp)
  bool memory_pageable = false;  // VK_EXT_pageable_device_local_memory
  bool memory_budget = false;    // VK_EXT_memory_budget: Device::card_memory knows what we hold and may hold
  bool swapchain = false;     // VK_KHR_swapchain
  bool present_wait = false;    // VK_KHR_present_id and VK_KHR_present_wait, or both in their second form: Swapchain::tells
  bool device_fault = false;    // VK_EXT_device_fault, turned on: DeviceConfig::tell_fault
  bool careful = false;         // DeviceConfig::careful, as far as the driver has it
  bool share_pictures = false;  // memory that another program on this card may use: VK_KHR_external_memory_win32 or _fd
  bool present_wait_2 = false;  // it is the second form, where each surface says whether it can
};

class CallThread;  // calls.h
class Device;
class Pool;
class Watch;  // watch.h
struct MemoryAsker;  // device.cpp

// One VkQueue. Every submission gets a point: a number that grows by one with each submit. `passed` and `wait`
// say when the GPU has done every submission up to a point. With timeline semaphores the point is the value the
// submit signals on the queue's semaphore; without them each submit gets its own VkFence. This is the host fence
// primitive that T-0045 builds the game's fences on.
class Queue {
 public:
  Queue() = default;
  Queue(const Queue&) = delete;
  Queue& operator=(const Queue&) = delete;

  // A wait of a submit: a binary semaphore (value 0), a timeline semaphore at a value, or, with no semaphore,
  // a point of another queue that the submit waits for on the host first (`host`).
  struct Wait {
    VkSemaphore semaphore = VK_NULL_HANDLE;
    uint64_t value = 0;
    VkPipelineStageFlags stages = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    Queue* host = nullptr;
  };
  struct Submit {
    const VkCommandBuffer* buffers = nullptr;
    uint32_t buffer_count = 0;
    const Wait* waits = nullptr;
    uint32_t wait_count = 0;
    const VkSemaphore* signals = nullptr;  // binary semaphores (a swap chain's ready semaphore)
    uint32_t signal_count = 0;
    const uint64_t* signal_values = nullptr;  // for each of them, where one is a timeline semaphore (dxgi.h)
    CallThread* calls = nullptr;  // that thread makes it, behind all that was written there before
  };

  bool valid() const { return handle != VK_NULL_HANDLE; }

  // Submits and returns the new point. 0 when vkQueueSubmit failed (the result says why), and at once with
  // VK_ERROR_DEVICE_LOST once the device is lost.
  uint64_t submit(const Submit& submit, VkResult* result = nullptr);
  // The point of the last submit (0 before the first).
  uint64_t mark() const;
  // Whether the GPU has done every submit up to the point. A point of 0 has always passed. True for every point
  // once the device is lost (Device::lost): nothing more will run, and no caller may wait for ever. But for the half a
  // second at most in which a card that stood comes to the end of its submits (Device::mark_stuck) it is the truth: who
  // hears yes writes over what they read.
  bool passed(uint64_t point);
  // Returns true once the GPU has done every submit up to the point, false on a timeout or a lost device (at once
  // when the device was lost before).
  bool wait(uint64_t point, uint64_t timeout_ns = UINT64_MAX);
  // A wait for this queue's point, for a submit on another queue. With host fences only there is no semaphore:
  // that submit then waits on the host first (`Wait::host` is this queue and `value` the point).
  Wait after(uint64_t point, VkPipelineStageFlags stages = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
  // vkQueuePresentKHR under the queue's lock. `handed_over`: a semaphore for the present to wait for. The queue then waits
  // for the info's own one first, by itself, and whatever another program submits to it in between comes after that.
  // `window` and `waits_for_screen`: for InDriver (watch.h).
  VkResult present(const VkPresentInfoKHR& info, VkSemaphore handed_over = VK_NULL_HANDLE, void* window = nullptr,
                   bool waits_for_screen = false);
  // vkQueueWaitIdle under the queue's lock, then every point has passed.
  void wait_idle();
  // Memory for a part of a sparse buffer (Features::sparse_buffers). It is there before the first command of the next
  // submit; the commands submitted before may read the buffer, but not that part's new content. A part once between two
  // submits; one that has memory already may get other memory only when no submit uses it any more. With Device::binder on it
  // is that one's to do.
  void bind(VkBuffer buffer, const VkSparseMemoryBind& part);
  // Waits until the driver has every submit made so far (Submit::calls). From any thread.
  void given() const;
  // For a bench of the processor's part alone: from now on a submit gives the GPU nothing, and its point has passed.
  void set_dry(bool dry) { dry_ = dry; }
  // A submit of this queue may wait for something that the program itself tells the card (Swapchain, `image_fence`).
  // Whoever waits for a point asks `word` meanwhile, every millisecond, whether it can be told now, since the thread
  // whose part that is may stand itself, and so does the watch ten times a second (watch.h). `word` says whether a submit
  // still waits. Null: nothing is told that way.
  // For a stop (Device::kStands): `numbers` is what that something is at, and `nudge` tells the card one more value that
  // lets no submit go on too early. It returns the value, or 0. Neither may wait for a lock for long.
  void set_word(std::function<bool()> word, std::function<std::string()> numbers = nullptr,
                std::function<uint64_t()> nudge = nullptr);

  VkQueue handle = VK_NULL_HANDLE;
  uint32_t family = UINT32_MAX;
  VkQueueFlags flags = 0;
  uint32_t timestamp_bits = 0;
  bool timeline = false;  // the points are a timeline semaphore

 private:
  friend class CallThread;
  friend class Device;
  struct Given;
  // The last submits and what they waited for, under books_: for a stop.
  struct Noted {
    uint64_t point = 0;
    int64_t at = 0;
    uint32_t buffers = 0, waits = 0, bound = 0;  // `bound`: parts of memory bound in front of it
    bool window = false;  // it signals something, as the submit does that writes the window's image
    std::array<std::pair<VkSemaphore, uint64_t>, 4> wait{};
  };
  bool make(const Given& given, VkFence fence, VkResult* result) const;
  void raise_done(uint64_t point);
  bool init(Device& device, uint32_t family, uint32_t index, VkQueueFlags flags, uint32_t timestamp_bits, bool timeline);
  void shutdown(bool stays = false);  // Device::stays: nothing of it is waited for or destroyed
  void retire_locked();
  VkFence take_fence_locked();
  void bind_locked(CallThread* calls);
  void note_submit(const Noted& noted);  // in the books, and handed over
  bool ask_word();
  void look_for_stop();
  const char* nudge(uint32_t step, uint64_t& told);
  const char* nudge_bound(bool though_not_there, uint64_t& told);
  uint64_t empty_submit();
  uint64_t let_go();  // tells kFarAhead more than what was asked for, and returns the last submit's point
  bool look_at_binds_locked();
  std::string numbers() const;
  // Takes the queue's lock when the card is through with all of it, and not before when there is a `word`: the thread
  // that tells the card may need the lock first.
  std::unique_lock<std::mutex> lock_idle();

  Device* device_ = nullptr;
  // Held during the driver's calls for this queue, so a thread that stands in one keeps it: whoever looks after a stop
  // never waits for it. `books_` is for what they need, and no call for a queue is made with it. It comes after lock_.
  mutable std::mutex lock_, books_;
  VkSemaphore semaphore_ = VK_NULL_HANDLE;  // the timeline
  // The binds since the last submit, the timeline of their own that the next submit waits for, and its last value, which is
  // under books_, as all of the binds' fences is.
  std::vector<std::pair<VkBuffer, VkSparseMemoryBind>> binds_;
  VkSemaphore bound_ = VK_NULL_HANDLE;
  uint64_t bound_value_ = 0;
  bool bound_new_ = false;  // no submit has waited for it yet
  bool binding_ = false;    // the driver has a bind in hand that raises it
  uint64_t bound_for_ = 0;  // the submit that waits for the last one, made at bound_at_
  int64_t bound_at_ = 0;
  // Each bind has a fence too, which tells one that is not done from one whose semaphore was not heard of. Those that have
  // not come, in order, and when a look found that all have, 0 before that.
  std::vector<VkFence> open_binds_;
  int64_t binds_came_ = 0;
  uint64_t next_ = 0;                       // the last point given out
  std::atomic<uint64_t> handed_{0};         // and one more while the driver has the submit in hand
  std::atomic<uint64_t> done_{0};           // a point known to have passed
  std::atomic<int64_t> moved_{0};           // when that last rose, in the steady clock's nanoseconds
  std::atomic<uint64_t> stands_{0};         // the point whose stop is in the log
  std::atomic<const char*> nudged_{nullptr};  // what was told once more since, last
  std::atomic<int64_t> nudged_at_{0};
  uint32_t stop_step_ = 0;  // this and what the last look saw: on the watch's hands alone
  std::atomic<uint32_t> stops_{0};  // stops that are over and in the log
  std::atomic<bool> told_of_{false};
  int64_t stop_looked_ = 0, stood_ = 0;  // the last look, and for so long it stands; the PC's sleep does not count
  std::array<Noted, 64> noted_{};
  struct Pending {
    uint64_t point;
    VkFence fence;
  };
  std::deque<Pending> pending_;  // host fences only: the submits not known to have passed, in order
  std::vector<VkFence> free_fences_;
  std::vector<VkFence> spent_fences_;  // passed while a host wait may still read them
  uint32_t waiters_ = 0;
  bool dry_ = false;
  std::atomic<CallThread*> calls_{nullptr};  // a submit went through it
  std::mutex word_lock_;
  std::function<bool()> word_;
  std::function<std::string()> word_numbers_;
  std::function<uint64_t()> word_nudge_;
  std::atomic<bool> has_word_{false};
};

// The heaps that lie on the card: their size, what this program holds of them, and what the system lets it hold just
// now. More than that, and Windows moves some of it into the PC's memory, where the card reads and writes it over the
// bus. `budget` is 0 when the driver does not say.
struct CardMemory {
  VkDeviceSize heap = 0, used = 0, budget = 0;
  bool over() const { return budget && used > budget; }
};

class Device {
 public:
  Device();
  Device(const Device&) = delete;
  Device& operator=(const Device&) = delete;
  ~Device();

  // The first card of order_physical_devices that works. `error`: why the first one of them did not, when none does.
  bool create(Instance& instance, const DeviceConfig& config, std::string* error);
  void destroy();

  // Every queue locked, always in the same order, with nothing on its way to the driver, and the graphics queue idle
  // when a submit there could wait for a word of ours. For calls of a maker's library that hands work to our queues
  // itself: two threads in a queue at once can lose a submit for good. Not from a thread that holds a queue.
  struct Held {
    std::unique_lock<std::mutex> binds, graphics, transfer, presenter;
    bool stands = false;  // a bind of memory never came
  };
  Held hold_queues();
  // vkDeviceWaitIdle with every queue locked.
  void wait_idle();
  // A question to the system: some 10 microseconds, and as long as Windows' own part of the graphics stands. From any thread.
  CardMemory card_memory() const;
  // For whoever draws a frame (docs/r2d/core.md, "The line of a long frame made long frames"): these never wait for the system. ask_memory has
  // a thread of its own ask, "BF Card Memory", and gives the question's number. memory_said: whether the answer to that question or to a later
  // one is there. known_memory: the last answer, all 0 before the first. BF_RENDER_MEMORY_THREAD=0: ask_memory asks itself, as it was before.
  // From any thread.
  uint64_t ask_memory() const;
  bool memory_said(uint64_t question, CardMemory& out) const;
  CardMemory known_memory() const;
  // A debug name, when debug utils are on.
  void name(VkObjectType type, uint64_t object, const char* text) const;

  // A lost device (NativeXRenderer 0.4.8.7, N01 of docs/move-0487.md: a GPU reset by the driver). Every call of the
  // backend that gets VK_ERROR_DEVICE_LOST marks the device lost; `lost` then stays true for the device's life.
  // NativeXRenderer had to guess it from a fence that stopped, because DiligentCore drops Vulkan's results in
  // release builds; here the result itself says so. Once lost, `Queue::passed` says every point has passed (as
  // NativeXRenderer's waits returned at once, so the game runs on to read DeviceLost() and tell the player),
  // `Queue::wait` returns false at once, and a submit is refused. The game side API answers DeviceLost() from it.
  bool lost() const { return lost_.load(std::memory_order_acquire); }
  // Notes the result of a Vulkan call: VK_ERROR_DEVICE_LOST marks the device lost (logged once, with `where`).
  // Returns the result.
  VkResult note(VkResult result, const char* where);
  // A submit that is not done so long after it was handed over, while the card finished nothing else: the log says
  // what every queue, its last submits and the window's images are at, with each semaphore's value as the driver has
  // it now. Sooner, from kNudges on, each of our own semaphores that this submit waits for, and that has come so far,
  // is told one value more, the bound memory's first, since a driver may have lost the wake of the submit. The log
  // says after which of them the card went on, and after kStandsLong the numbers once more. If the driver has not
  // bound the memory by then, the program says that it has (may_say_bound): what is written to such a part is lost,
  // and a card that stands costs the match. Each line begins with "the card stood" (docs/r2d/platform.md, "A stop for
  // good"). The numbers come once more after kStandsLonger. After kStandsForGood nothing helped: the device counts as
  // lost, so the player is told and the game closes, instead of a picture that stands with the sound going on. The
  // driver knows nothing of that and would wait for the card for ever, so from then on nobody asks it to wait, and
  // nothing of the device is destroyed (`stuck`). All that the submits wait for is told then, far ahead, so that the
  // card comes to their end: a program that ends before that can stay behind, with its files and its memory held.
  static constexpr std::chrono::milliseconds kNudges{100}, kStands{500}, kStandsLong{3000}, kStandsLonger{15000},
      kStandsForGood{30000};
  bool stuck() const { return stuck_.load(std::memory_order_acquire); }
  // The rule (docs/renderer-backend.md, "Nothing waits for a word"): a submit is handed over only when all that it waits for
  // was handed over or given. A picture that is shown while a submit of any queue waits for a value that this program
  // still has to give can lock Vulkan's calls for good (NVIDIA's driver 621.47), and Vulkan forbids it for what the picture
  // itself depends on. Such submits are noted, and `present` asks here: what is still open, for the log, or nothing. From
  // any thread.
  std::string open_word();
  // `present` then shows no such picture. For a developers' build, where the way before (PresenterConfig::in_order) is off.
  std::atomic<bool> refuses_open_words{false};
  // Whether the driver would wait for something that never comes wherever a part of this device is destroyed: `stuck`, or a bind
  // that stands (binder.h). Then it stays as it is until the process ends. Waits a moment for that word.
  bool stays();
  // The card has just been let go and works off what stood, half a second at most.
  bool ending() const;
  // From any thread, whoever holds what: it waits for nothing. `why` null: at the end of the program, so nobody is told that
  // a card was lost.
  void mark_stuck(const char* why = "the card stands, and nothing that the program can tell it lets it go on");
  // The program ends now, and its threads wherever they are. A submit that still waits for a word of theirs would hold the
  // card for good. So the submits made so far are waited for while the card goes on with them, kStandsLong at most, and
  // when it does nothing for kStands they are let go as by `mark_stuck`.
  void end_of_program();
  void tell_stop(int level, uint64_t point, double seconds, const char* queue);
  // For the watch (watch.h): every queue with a submit that is out.
  void look_for_stops();
  // Two calls that make a driver, and Windows, look at their queues again: an empty submit on each queue but this one, and
  // a piece of memory made and given back. False when it was not to be had.
  bool poke_the_others(const Queue& stands);
  bool poke_memory();
  Watch* watch() const { return watch_.get(); }
  // `stuck`, or a call into the driver has been under way for kStands.
  bool stands() const;
  // Marks the device lost without a Vulkan result: for tests, and for a caller that found it another way.
  void mark_lost(const char* why);
  void tell_fault();  // what the driver says of a lost card (DeviceConfig::tell_fault), into the log
  // Who is told when the device is lost, at once when it is by now: by the thread that found it, so it waits for nobody.
  void when_lost(void (*told)());

  // A sampler for a combined image sampler that has none of its own (NativeXRenderer 0.4.8.7, N06, DiligentCore
  // patch 0012): linear, every level, clamped to the edge, transparent black border. The Vulkan spec forbids a null
  // sampler there, and NVIDIA's driver crashed on one. Made on first use, from any thread; the first 16 uses are
  // logged as warnings with `who`, so the pass can be given a sampler of its own. VK_NULL_HANDLE when it cannot be
  // made. Destroyed with the device.
  VkSampler fallback_sampler(const char* who = nullptr);

  // The queue for uploads and readbacks: the transfer queue when there is one, else the graphics queue.
  Queue& upload_queue() { return transfer.valid() ? transfer : graphics; }
  // The queue that presents to the surface of the config: one of its own, else the graphics queue.
  Queue& present_queue() { return presenter.valid() ? presenter : graphics; }

  Instance* instance = nullptr;
  Functions fn;
  std::shared_ptr<Pool> pool;  // DeviceConfig::pool; null: none
  // The functions without the pool, for whoever keeps its pipelines itself.
  const Functions& direct() const;
  VkPhysicalDevice physical = VK_NULL_HANDLE;
  int32_t physical_index = -1;
  VkDevice handle = VK_NULL_HANDLE;
  uint32_t api = 0;  // the lower of the instance's and the device's version
  VkPhysicalDeviceProperties properties{};
  VkDriverId driver_id = VkDriverId(0);  // whose driver it is, 0 when the device does not say (Vulkan 1.1)
  // The program may say for a bind that it is done, though the driver's own word, a lower value, may still come. Vulkan does
  // not allow that. Seen to do no harm with NVIDIA's driver on Windows, so it is true there alone (Queue::nudge_bound).
  bool may_say_bound = false;
  VkPhysicalDeviceMemoryProperties memory{};
  Features features;
  Queue graphics;   // graphics and compute; draws, clears, resolves, presents when it can
  Queue transfer;   // a family with transfer and without graphics, when there is one and it was asked for
  Queue presenter;  // for presents alone: DeviceConfig::own_present_queue, or the graphics family cannot present
  Binder binder;    // DeviceConfig::bind_wait

 private:
  friend class Queue;
  bool create_on(VkPhysicalDevice card, int32_t index, const DeviceConfig& config, std::string* error);
  VkDeviceSize budget_ = 0;  // DeviceConfig::budget
  void let_go(bool at_the_end);
  void end_on_hands();
  void note_word(Queue& queue, uint64_t point, VkSemaphore semaphore, uint64_t value);
  struct Word {
    Queue* queue = nullptr;  // whose submit, `point`, waits for it
    uint64_t point = 0;
    VkSemaphore semaphore = VK_NULL_HANDLE;
    uint64_t value = 0;
  };
  std::mutex words_lock_;
  std::vector<Word> words_;
  std::atomic<uint32_t> open_words_{0}, words_told_{0};
  std::atomic<bool> lost_{false}, stuck_{false};
  std::atomic<int64_t> ending_until_{0};
  std::atomic<void (*)()> when_lost_{nullptr};
  std::unique_ptr<Watch> watch_;
  std::shared_ptr<MemoryAsker> asker() const;
  mutable std::mutex asker_lock_;
  mutable std::shared_ptr<MemoryAsker> asker_;  // its thread has it too, and may stay in the driver when the device is gone
  std::mutex fallback_lock_;
  VkSampler fallback_ = VK_NULL_HANDLE;
  std::atomic<uint32_t> fallback_uses_{0};
};

// ---------------------------------------------------------------------------------------------------------------
// Memory: a small allocator of our own. Each memory type has blocks (64 MiB by default) cut into pieces by a first
// fit free list. Buffers and linear images share blocks; optimal images have blocks of their own, so the
// bufferImageGranularity rule never applies. A request larger than half a block gets memory of its own.
// Host visible blocks stay mapped.

enum class MemoryUse : uint8_t {
  kDevice,    // device local; the GPU only. On a card that is full the PC's memory
  kUpload,    // host visible, written by the CPU, read by the GPU: staging, dynamic data
  kReadback,  // host visible, cached where the device has it: written by the GPU, read by the CPU
};

struct Allocation {
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkDeviceSize offset = 0;
  VkDeviceSize size = 0;
  uint8_t* mapped = nullptr;  // host visible memory: the address of `offset`
  uint32_t type = UINT32_MAX;
  bool coherent = true;
  bool off_card = false;  // kDevice, but in the PC's memory
  void* block = nullptr;  // the allocator's
};

struct Buffer {
  VkBuffer handle = VK_NULL_HANDLE;
  VkDeviceSize size = 0;
  Allocation memory;
  uint8_t* data() const { return memory.mapped; }
};

struct Image {
  VkImage handle = VK_NULL_HANDLE;
  uint64_t serial = 0;  // its number, never used twice: a later image may get this one's handle
  VkFormat format = VK_FORMAT_UNDEFINED;
  VkExtent3D extent{};
  uint32_t mips = 0;
  uint32_t layers = 0;
  Allocation memory;
};

// How the card's memory is cut (memory.cpp).
struct MemoryPlan {
  VkDeviceSize texture_block = 0;  // the size of a block for what is only read; 0: as the others
  VkDeviceSize own_target = 0;     // an image drawn into gets memory of its own from this size on; 0: from half a block
  bool apart = true;               // what is drawn into, buffers, and textures never share a block
  bool weights = true;             // with VK_EXT_memory_priority: a full card gives up the textures first
};

// What a piece of memory holds. The allocator keeps it for its choice of a block and for a developer's list.
struct MemoryPiece {
  VkDeviceSize offset = 0;  // in the block
  VkDeviceSize size = 0;
  VkFlags usage = 0;                      // VkImageUsageFlags, or VkBufferUsageFlags
  VkFormat format = VK_FORMAT_UNDEFINED;  // of an image; undefined for a buffer
  VkExtent3D extent{};
  uint32_t mips = 0;
  uint32_t layers = 0;
  uint32_t samples = 0;
};
struct MemoryBlock {
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkDeviceSize size = 0;
  VkDeviceSize used = 0;
  uint32_t type = 0;
  bool dedicated = false;
  std::vector<MemoryPiece> pieces;  // by their offset
};

class Allocator {
 public:
  Allocator();  // out of line, as the destructor
  Allocator(const Allocator&) = delete;
  Allocator& operator=(const Allocator&) = delete;
  ~Allocator();  // out of line: Block is complete only in memory.cpp

  bool create(Device& device, VkDeviceSize block_size = VkDeviceSize(64) << 20, const MemoryPlan& plan = {});
  // Frees every block. Every buffer and image made here must be destroyed first.
  void destroy();

  // `holds` says what the piece is for (its offset and size are filled in here).
  bool allocate(const VkMemoryRequirements& requirements, MemoryUse use, bool linear, Allocation& out,
                const MemoryPiece& holds = {});
  void free(Allocation& allocation);

  bool make_buffer(VkDeviceSize size, VkBufferUsageFlags usage, MemoryUse use, Buffer& out);
  bool make_image(const VkImageCreateInfo& info, MemoryUse use, Image& out);
  // The GPU must be done with them (a passed point).
  void destroy(Buffer& buffer);
  void destroy(Image& image);

  // For memory that is not host coherent: after a CPU write, before the GPU reads (flush), and after the GPU
  // wrote, before a CPU read (invalidate). Nothing to do on coherent memory. Offsets are in the allocation.
  void flush(const Allocation& allocation, VkDeviceSize offset = 0, VkDeviceSize size = VK_WHOLE_SIZE);
  void invalidate(const Allocation& allocation, VkDeviceSize offset = 0, VkDeviceSize size = VK_WHOLE_SIZE);

  // The memory types in the order they are tried for a use, among those the bits allow.
  std::vector<uint32_t> types_for(uint32_t type_bits, MemoryUse use) const;

  struct Stats {
    uint64_t blocks = 0;
    uint64_t block_bytes = 0;
    uint64_t used_bytes = 0;
    uint64_t allocations = 0;
    uint64_t dedicated = 0;
  };
  Stats stats() const;
  // Every block and what lies in it.
  void list(std::vector<MemoryBlock>& out) const;
  // How often the card had no room for what belongs there: it got the PC's memory, or none.
  uint64_t refusals() const;

  Device* device() const { return device_; }

 private:
  struct Block;
  bool allocate_in(uint32_t type, const VkMemoryRequirements& requirements, bool linear, uint32_t kind,
                   const MemoryPiece& holds, Allocation& out);
  bool new_block(uint32_t type, VkDeviceSize size, bool linear, uint32_t kind, bool dedicated, Block*& out);
  void range(const Allocation& allocation, VkDeviceSize offset, VkDeviceSize size, VkMappedMemoryRange& out) const;

  Device* device_ = nullptr;
  VkDeviceSize block_size_ = 0;
  MemoryPlan plan_;
  mutable std::mutex lock_;
  std::vector<std::unique_ptr<Block>> blocks_;
  uint64_t used_ = 0;
  uint64_t allocations_ = 0;
  VkDeviceSize off_card_ = 0, off_card_told_ = 0;
  uint64_t refusals_ = 0;
  // The size that a memory type refused last. Nothing as large is asked of it for a second, or until memory is free
  // again: on a full card each question costs time.
  struct Refused {
    VkDeviceSize size = 0;
    std::chrono::steady_clock::time_point at;
  };
  Refused refused_[VK_MAX_MEMORY_TYPES];
};

// ---------------------------------------------------------------------------------------------------------------
// Upload staging: a ring in one upload buffer. `reserve` gives a piece to write; `close` gives the point of the
// submit that reads the pieces reserved since the last close, and they are free again once the queue has passed
// it. A full ring waits for its oldest point. A piece larger than the ring is refused: the caller makes a buffer
// of its own for it.

class Staging {
 public:
  Staging() = default;
  Staging(const Staging&) = delete;
  Staging& operator=(const Staging&) = delete;
  ~Staging() { destroy(); }

  bool create(Allocator& allocator, Queue& queue, VkDeviceSize capacity);
  void destroy();

  struct Slice {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceSize offset = 0;
    VkDeviceSize size = 0;
    uint8_t* data = nullptr;
  };
  // `alignment` is a power of two. False when the piece is larger than the ring, or when the pieces not closed
  // yet fill it (close and submit them first).
  bool reserve(VkDeviceSize size, VkDeviceSize alignment, Slice& out);
  // The reservations since the last close are read by the submit with this point on the ring's queue. Flushes
  // them when the memory is not coherent.
  void close(uint64_t point);

  VkDeviceSize capacity() const { return capacity_; }
  uint64_t waits() const { return waits_; }  // how often a reserve waited for the GPU

 private:
  bool release_oldest();

  Allocator* allocator_ = nullptr;
  Queue* queue_ = nullptr;
  Buffer buffer_;
  VkDeviceSize capacity_ = 0;
  VkDeviceSize head_ = 0;  // where the next piece goes
  VkDeviceSize tail_ = 0;  // the start of the oldest piece still in use
  VkDeviceSize open_begin_ = 0;
  bool open_ = false;  // pieces reserved since the last close
  bool live_ = false;  // any piece in use
  struct Segment {
    VkDeviceSize begin, end;
    uint64_t point;
  };
  std::deque<Segment> segments_;
  uint64_t waits_ = 0;
};

// ---------------------------------------------------------------------------------------------------------------
// Command buffers.

// A pool for one thread: primary command buffers for one submit each, reused once the queue has passed the point
// of their submit.
class CommandPool {
 public:
  CommandPool() = default;
  CommandPool(const CommandPool&) = delete;
  CommandPool& operator=(const CommandPool&) = delete;
  ~CommandPool() { destroy(); }

  bool create(Device& device, Queue& queue);
  void destroy();  // waits for the queue to pass every submit of the pool

  // From now on that thread records and submits the buffers of this pool (calls.h), or the caller again (null). None of
  // them is open now.
  void through(CallThread* calls);

  // A command buffer in the recording state. VK_NULL_HANDLE on failure.
  VkCommandBuffer begin();
  // Ends it and submits it with the waits and signals. Returns the point (0 on failure; the buffer is reused).
  // `front`, another buffer of `begin`, is ended too and runs before it in the same submit.
  uint64_t submit(VkCommandBuffer buffer, const Queue::Wait* waits = nullptr, uint32_t wait_count = 0,
                  const VkSemaphore* signals = nullptr, uint32_t signal_count = 0,
                  VkCommandBuffer front = VK_NULL_HANDLE);

  Queue& queue() const { return *queue_; }

 private:
  Device* device_ = nullptr;
  Queue* queue_ = nullptr;
  CallThread* calls_ = nullptr;
  VkCommandPool pool_ = VK_NULL_HANDLE;
  struct Used {
    VkCommandBuffer buffer;
    uint64_t point;
  };
  std::deque<Used> used_;
  std::vector<VkCommandBuffer> free_;
};

// The command buffers of the frames in flight: one pool for each frame slot, reset when the slot comes round
// again, after its last submit has passed.
class FrameRing {
 public:
  FrameRing() = default;
  FrameRing(const FrameRing&) = delete;
  FrameRing& operator=(const FrameRing&) = delete;
  ~FrameRing() { destroy(); }

  bool create(Device& device, Queue& queue, uint32_t frames = 2);
  void destroy();  // waits for the queue to pass every frame

  // Starts the next frame: waits until the slot's last frame has passed, resets its pool and returns its first
  // command buffer in the recording state.
  VkCommandBuffer begin();
  // Another command buffer of the same frame, submitted after the ones before it.
  VkCommandBuffer extra();
  // Ends the frame's command buffers and submits them in order. Returns the frame's point (0 on failure).
  uint64_t submit(const Queue::Wait* waits = nullptr, uint32_t wait_count = 0, const VkSemaphore* signals = nullptr,
                  uint32_t signal_count = 0);

  uint32_t frames() const { return uint32_t(slots_.size()); }
  uint32_t slot() const { return slot_; }
  uint64_t frame() const { return frame_; }  // frames begun so far
  uint64_t waits() const { return waits_; }  // how often begin waited for the GPU

 private:
  struct Slot {
    VkCommandPool pool = VK_NULL_HANDLE;
    std::vector<VkCommandBuffer> buffers;
    uint32_t used = 0;
    uint64_t point = 0;
  };
  VkCommandBuffer next_buffer(Slot& slot);

  Device* device_ = nullptr;
  Queue* queue_ = nullptr;
  std::vector<Slot> slots_;
  uint32_t slot_ = 0;
  uint64_t frame_ = 0;
  bool recording_ = false;
  uint64_t waits_ = 0;
};

// ---------------------------------------------------------------------------------------------------------------
// The swap chain on the window surface, and its rebuild on a resize. What is shown, and when, is T-0045's.

struct SwapchainConfig {
  VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR;  // FIFO when the surface does not have it
  uint32_t images = 3;                               // asked for, within the surface's limits (NativeXRenderer: 3)
  // NativeXRenderer's RGBA8 UNORM: the guest's front buffer is already gamma corrected, so no sRGB format. Then
  // R8G8B8A8_UNORM, B8G8R8A8_UNORM, then the surface's first.
  VkFormat format = VK_FORMAT_R8G8B8A8_UNORM;
  VkColorSpaceKHR color_space = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
  VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  bool sleep_for_image = true;  // acquire waits by itself; off: the driver does (swapchain.cpp, wait_asleep)
  // Who tells the card that an image is free. Off: the driver, with a semaphore that the submit waits for. When that word
  // never comes the card's queue stands for ever, and the game with it (seen once: docs/r2d/platform.md, "A stop for
  // good"). On: the driver signals a fence and the program tells the card, with a value of a timeline semaphore. Then the
  // wait has an end. It stays off where the device has no timeline semaphores.
  bool image_fence = false;
  bool told = true;  // off: no line in the log of the new swap chain, where one is made again and again
  // Windows: the pictures go through a swap chain of DXGI, made by us, and not of the driver's (dxgi.h). For the modes
  // without V-Sync alone. Where it cannot be made the driver's is, and it is not tried again in this program.
  bool by_dxgi = false;
};

class Swapchain {
 public:
  Swapchain() = default;
  Swapchain(const Swapchain&) = delete;
  Swapchain& operator=(const Swapchain&) = delete;
  ~Swapchain() { destroy(); }

  enum class Status : uint8_t { kOk, kSuboptimal, kOutOfDate, kTimeout, kZeroSize, kFailed };

  struct Frame {
    uint32_t index = 0;
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkSemaphore acquired = VK_NULL_HANDLE;  // the submit that draws into the image waits for it (`wait`)
    VkSemaphore ready = VK_NULL_HANDLE;     // and signals this one; present waits for it
    uint64_t value = 0;                     // by_fence: the value of `acquired`
    uint32_t slot = 0;
  };

  // `width` and `height` are the window's client size, used when the surface leaves the size to the swap chain.
  // A window of zero size (minimized) makes no swap chain yet: `handle` stays null and acquire says kZeroSize.
  bool create(Device& device, Surface& surface, const SwapchainConfig& config, uint32_t width, uint32_t height,
              std::string* error);
  // After a resize, or when acquire or present said kOutOfDate or kSuboptimal. Waits for the device to be idle.
  bool rebuild(uint32_t width, uint32_t height, std::string* error = nullptr);
  // `keep`: another one follows on the same device, so what DXGI's way took long to make stays.
  void destroy(bool keep = false);
  // There is one, the driver's or DXGI's.
  bool made() const { return handle || by_dxgi(); }
  bool by_dxgi() const { return dxgi_ && dxgi_->made(); }
  // DXGI's way failed once in this program.
  static bool dxgi_refused();

  // After kOk or kSuboptimal the caller must submit a wait for `acquired` that signals `ready` on the graphics
  // queue, then call present with that submit's point.
  Status acquire(Frame& out, uint64_t timeout_ns = UINT64_MAX);
  // What that submit waits for: with `by_fence` nothing at all when the image is free by now, as it nearly always is. To
  // be asked right before the submit.
  Queue::Wait wait(const Frame& frame, VkPipelineStageFlags stages);
  // SwapchainConfig::image_fence. Before present the caller waits until the image `arrives`, which lets the submit that
  // waits for it go on. kLate when the time is over first: it may ask again, or `give_up`. Then the submit goes on
  // without the image, which must not be shown, and the swap chain has to be made again. Both from any thread.
  enum class Arrival : uint8_t { kThere, kLate, kGivenUp };
  bool by_fence() const { return arrived_ != VK_NULL_HANDLE; }
  Arrival arrives(const Frame& frame, uint64_t timeout_ns);
  void give_up(const Frame& frame);
  // The driver's wait for an image came back long before its time, with no image (wait_for_image).
  bool ends_early() const { return ends_early_.load(); }
  // So many submits had to wait for their image.
  uint64_t image_waits();
  // `id`: what wait_until_seen calls this picture, larger than the one before it, or 0. `in_order`: what wrote the image was
  // the last submit of the queue that shows, so nothing has to be handed over to it.
  Status present(const Frame& frame, uint64_t point, uint64_t id = 0, bool in_order = false);
  // Whether the driver says when a picture is on the screen (Features::present_wait), for this window too.
  bool tells() const { return device_ && !by_dxgi() && (device_->features.present_wait_2 ? tells_2_ : device_->features.present_wait); }
  // With `tells`: waits until the screen shows that picture or a later one. False when the time is over first. Any thread,
  // but not beside `rebuild` or `destroy`.
  bool wait_until_seen(uint64_t id, uint64_t timeout_ns) const;

  VkSwapchainKHR handle = VK_NULL_HANDLE;
  VkFormat format = VK_FORMAT_UNDEFINED;
  VkColorSpaceKHR color_space = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
  VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR;
  VkExtent2D extent{};
  VkImageUsageFlags usage = 0;  // of its images: what was asked for, as far as the surface has it
  std::vector<VkImage> images;
  std::vector<VkImageView> views;
  uint32_t generation = 0;  // swap chains made so far
  // What the last destroy() and the last create() or rebuild() waited for, in milliseconds: until the card had nothing left
  // to do, for the driver to end the old one, and to make the new one.
  struct Took {
    double idle = 0.0, ended = 0.0, made = 0.0;
  } took;
  // Before a present on a queue of its own, that queue waits for the picture. Recorders and overlays take or draw on the
  // picture there when it is shown, and some of them wait for no semaphore: with one queue its order was enough. They got
  // a picture that was not drawn yet. Off: as it was, for a test.
  bool hands_over = true;

 private:
  bool make(uint32_t width, uint32_t height, std::string* error);
  bool drop(std::string* error, const char* text);  // a new swap chain that is only half made
  void release_images();
  void release_semaphores();
  bool look();  // Queue::set_word
  bool look_locked();
  void wait_for_image(VkFence fence, uint64_t timeout_ns);
  std::atomic<bool> ends_early_{false};
  void tell_locked(uint64_t value);
  std::string numbers();
  uint64_t nudge();
  void give_up_locked(uint64_t value);

  Device* device_ = nullptr;
  Surface* surface_ = nullptr;
  SwapchainConfig config_;
  enum class Image : uint8_t { kNone, kAsked, kThere, kGivenUp };
  struct AcquireSlot {
    VkSemaphore semaphore = VK_NULL_HANDLE;
    uint64_t point = 0;  // the submit that waited for it
    // by_fence, all but the fence itself under arrivals_:
    VkFence fence = VK_NULL_HANDLE;
    uint64_t value = 0;
    Image image = Image::kNone;
    bool waited = false;  // a submit waits for the value
    std::chrono::steady_clock::duration stood{};  // for so long
  };
  std::vector<AcquireSlot> acquire_;
  std::mutex arrivals_;
  VkSemaphore arrived_ = VK_NULL_HANDLE;  // the timeline: every image up to its value is there
  // Each image has the value so far above the one before it. The values between are for `nudge`.
  static constexpr uint64_t kPerImage = 4;
  uint64_t last_value_ = 0, told_ = 0;    // the last image asked for, and the last value told
  uint64_t owed_ = 0;                     // a value that the driver would not take
  std::chrono::steady_clock::time_point looked_{};  // the last look
  uint64_t image_waits_ = 0;
  std::vector<VkSemaphore> ready_, handed_over_;  // one for each image
  uint32_t next_acquire_ = 0;
  bool make_by_dxgi(VkExtent2D size);
  bool make_views(std::string* error);
  std::unique_ptr<DxgiChain> dxgi_;
  bool tells_2_ = false;  // Features::present_wait_2, and this surface can
};

}  // namespace bf::render::backend
