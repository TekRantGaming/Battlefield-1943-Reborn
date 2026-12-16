// NativeXRenderer - see device.h.

#include "device.h"
#include "xess.h"
#include "cpu_cores.h"

#include "diag.h"
#include "queries.h"

#include <native_x_renderer/native_x_renderer.h>
#include <rex/cvar.h>
#include <rex/logging.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <atomic>
#include <stdexcept>
#include <chrono>
#include <mutex>
#include <vector>
#include <thread>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>

#if defined(__APPLE__)
#include <dlfcn.h>
#include <mach-o/dyld.h>

#include <filesystem>
#include <system_error>
#endif

#include "EngineFactoryVk.h"
#include "GraphicsAccessories.hpp"
#include "CommandQueue.h"
#include "Fence.h"
#include "NativeWindow.h"
// DiligentCore's Vulkan interfaces take Vulkan's types from the includer (its functions are loaded by volk).
#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <vulkan/vulkan_core.h>
#include "../thirdparty/diligent-core/ThirdParty/volk/volk.h"  // vkCreateSwapchainKHR's pointer (NXR_TEST_SWAPCHAIN_FAIL)
#include "SwapChainVk.h"
#include "RenderDeviceVk.h"
#include "DeviceContextVk.h"
#include "ThreadPool.hpp"
#include "ObjectBase.hpp"
#include "RefCntAutoPtr.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__linux__)
#include <cstdio>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#elif defined(__APPLE__)
#include <mach/mach.h>
#include <pthread.h>
#include <unistd.h>
#endif

// D172: DiligentCore's dynamic heap, host-visible system memory held for the whole run (resident: it is mapped and
// written every frame). Battlefield 1943 Reborn in play needs under 16 MB of it; a level's load between 32 and 64 MB.
REXCVAR_DEFINE_BOOL(native_x_renderer_xess_device, false, "NativeXRenderer",
                    "Make the Vulkan device with Intel XeSS's extensions even when XeSS is not the antialiasing at the "
                    "start, so that it can be chosen live (D804; read at startup)");
REXCVAR_DEFINE_INT32(native_x_renderer_dynamic_heap_mb, 256, "NativeXRenderer",
                     "Size of DiligentCore's dynamic heap in MB (D172): system memory for the draws' constants and "
                     "uploads, held for the whole run; when it is short, DiligentCore waits for the GPU");
REXCVAR_DEFINE_INT32(native_x_renderer_compile_threads, 0, "NativeXRenderer",
                     "Threads compiling pipelines (D135): 0 = the hardware's threads less two, from 4 to 16; -1 = all "
                     "of them; never more than the machine's threads and its free memory take (D262). Below normal "
                     "priority so the game's own threads come first");
REXCVAR_DEFINE_INT32(native_x_renderer_compile_threads_apu, 6, "NativeXRenderer",
                     "Threads compiling pipelines at most on a power-limited APU (D257: the GPU is integrated and the "
                     "system has a battery: handhelds, laptops on their own graphics), when compile_threads is 0; "
                     "0 = no cap (D135's count everywhere)");

namespace native_x_renderer {
namespace {
using namespace Diligent;
// D257: the system runs on a battery of its own (a handheld, a laptop): a controller's or a mouse's battery does not
// count (Linux: power_supply scope "Device"; Windows: GetSystemPowerStatus reports the system's only).
bool SystemHasBattery() {
#ifdef _WIN32
  SYSTEM_POWER_STATUS status{};
  return GetSystemPowerStatus(&status) && status.BatteryFlag != 128 && status.BatteryFlag != 255;
#elif defined(__linux__)
  std::error_code ec;
  for (const auto& entry : std::filesystem::directory_iterator("/sys/class/power_supply", ec)) {
    auto read = [&](const char* name) {
      std::ifstream file(entry.path() / name);
      std::string value;
      std::getline(file, value);
      return value;
    };
    if (read("type") == "Battery" && read("scope") != "Device") return true;
  }
  return false;
#else
  return false;
#endif
}
// D257: the GPU the device will be made on is integrated (vulkan_device's, or DiligentCore's own choice: a discrete
// GPU before an integrated one) and the system has a battery.
bool PowerLimitedApu(IEngineFactoryVk* factory, int32_t vulkan_device) {
  if (!factory || !SystemHasBattery()) return false;
  Uint32 count = 0;
  factory->EnumerateAdapters(Version{1, 0}, count, nullptr);
  std::vector<GraphicsAdapterInfo> adapters(count);
  if (count) factory->EnumerateAdapters(Version{1, 0}, count, adapters.data());
  if (vulkan_device >= 0 && uint32_t(vulkan_device) < count)
    return adapters[size_t(vulkan_device)].Type == ADAPTER_TYPE_INTEGRATED;
  bool integrated = false;
  for (const GraphicsAdapterInfo& adapter : adapters) {
    if (adapter.Type == ADAPTER_TYPE_DISCRETE) return false;
    integrated = integrated || adapter.Type == ADAPTER_TYPE_INTEGRATED;
  }
  return integrated;
}
// D135: the compilation threads, at normal priority while the stored pipelines are made at start (the game waits on
// them behind its setup screen: below normal there, a warm start took 3 to 5 s against 1.7 s), below normal after.
std::mutex g_compile_threads_mutex;
std::vector<uint64_t> g_compile_threads;  // HANDLE on Windows, the thread id on Linux
bool g_compile_threads_low = false;
// D266: a draw waits for its pipeline in play: the threads at normal priority for that frame, low again after it.
bool g_compile_threads_boost = false;
bool CompileThreadsLowNow() { return g_compile_threads_low && !g_compile_threads_boost; }

void ApplyCompilePriority(uint64_t thread, bool low) {
#ifdef _WIN32
  SetThreadPriority(reinterpret_cast<HANDLE>(thread), low ? THREAD_PRIORITY_BELOW_NORMAL : THREAD_PRIORITY_NORMAL);
#elif defined(__linux__)
  setpriority(PRIO_PROCESS, id_t(thread), low ? 5 : 0);  // a thread's own nice value on Linux
#elif defined(__APPLE__)
  // macOS: another thread's priority is set with pthread_setschedparam. 31 is the default the game's threads run at.
  sched_param param{};
  param.sched_priority = low ? 20 : 31;
  pthread_setschedparam(reinterpret_cast<pthread_t>(thread), SCHED_OTHER, &param);
#else
  (void)thread, (void)low;
#endif
}

// The memory this machine could give the compilers now, without swapping: 0 where it cannot be read.
uint64_t AvailableMemory() {
#ifdef _WIN32
  MEMORYSTATUSEX status{};
  status.dwLength = sizeof(status);
  return GlobalMemoryStatusEx(&status) ? status.ullAvailPhys : 0;
#elif defined(__linux__)
  // The kernel's own estimate (MemAvailable): free memory and the caches it can drop.
  FILE* f = std::fopen("/proc/meminfo", "r");
  if (!f) return 0;
  char line[128];
  unsigned long long kb = 0;
  while (std::fgets(line, sizeof(line), f) && std::sscanf(line, "MemAvailable: %llu kB", &kb) != 1) {
  }
  std::fclose(f);
  return uint64_t(kb) * 1024;
#elif defined(__APPLE__)
  // Free pages, and the inactive and speculative ones macOS takes back before it swaps.
  vm_statistics64_data_t vm{};
  mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
  if (host_statistics64(mach_host_self(), HOST_VM_INFO64, reinterpret_cast<host_info64_t>(&vm), &count) !=
      KERN_SUCCESS)
    return 0;
  return (uint64_t(vm.free_count) + vm.inactive_count + vm.speculative_count) * uint64_t(sysconf(_SC_PAGESIZE));
#else
  return 0;
#endif
}

// D262: the most compilation threads this machine takes now: its hardware threads, and one for each 512 MB of memory
// available beyond 1 GB left to the game. A Metal, NVIDIA or Mesa compiler holds a few hundred MB for one of the game's
// largest pipelines (MoltenVK's MSAA variants ran Apple's compiler out of memory, D260). Measured on a cold Metal cache
// (an M4 Max, 14 threads): 14 compiler processes held 3.6 to 3.8 GB, about 265 MB each, the largest 2 GB.
uint32_t CompileThreadLimit() {
  const uint32_t hardware = std::max(1u, std::thread::hardware_concurrency());
  const uint64_t available = AvailableMemory(), kept = 1ull << 30, each = 512ull << 20;
  if (available == 0) return hardware;
  const uint64_t by_memory = available > kept ? (available - kept) / each : 0;
  return uint32_t(std::clamp<uint64_t>(by_memory, 1, hardware));
}
}  // namespace

void RegisterCompileThread() {
  uint64_t thread = 0;
#ifdef _WIN32
  HANDLE handle = nullptr;
  DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &handle, 0, FALSE,
                  DUPLICATE_SAME_ACCESS);
  thread = reinterpret_cast<uint64_t>(handle);
#elif defined(__linux__)
  thread = uint64_t(syscall(SYS_gettid));
#elif defined(__APPLE__)
  thread = reinterpret_cast<uint64_t>(pthread_self());
#endif
  std::lock_guard<std::mutex> lock(g_compile_threads_mutex);
  g_compile_threads.push_back(thread);
  ApplyCompilePriority(thread, CompileThreadsLowNow());
}

namespace {
using namespace Diligent;
// The compilation pool DiligentCore gets: its own pool behind it, every call passed on, the tasks it queued known
// (weakly), so CancelQueuedCompiles can take the waiting ones off with the pool's own RemoveTask.
class CompilePool final : public ObjectBase<IThreadPool> {
 public:
  using TBase = ObjectBase<IThreadPool>;
  CompilePool(IReferenceCounters* counters, RefCntAutoPtr<IThreadPool> inner)
      : TBase(counters), inner_(std::move(inner)) {}
  IMPLEMENT_QUERY_INTERFACE_IN_PLACE(IID_ThreadPool, TBase)

  bool DILIGENT_CALL_TYPE EnqueueTask(IAsyncTask* task, IAsyncTask** prerequisites, Uint32 count) override final {
    if (task) {
      std::lock_guard<std::mutex> lock(mutex_);
      // The finished ones dropped from time to time, so the list stays the size of what is waiting.
      if (++enqueued_ % 256 == 0)
        std::erase_if(tasks_, [](RefCntWeakPtr<IAsyncTask>& w) {
          RefCntAutoPtr<IAsyncTask> t = w.Lock();
          return !t || t->IsFinished();
        });
      tasks_.emplace_back(task);
    }
    return inner_->EnqueueTask(task, prerequisites, count);
  }
  bool DILIGENT_CALL_TYPE ReprioritizeTask(IAsyncTask* task) override final { return inner_->ReprioritizeTask(task); }
  void DILIGENT_CALL_TYPE ReprioritizeAllTasks() override final { inner_->ReprioritizeAllTasks(); }
  bool DILIGENT_CALL_TYPE RemoveTask(IAsyncTask* task) override final { return inner_->RemoveTask(task); }
  void DILIGENT_CALL_TYPE WaitForAllTasks() override final { inner_->WaitForAllTasks(); }
  Uint32 DILIGENT_CALL_TYPE GetQueueSize() override final { return inner_->GetQueueSize(); }
  Uint32 DILIGENT_CALL_TYPE GetRunningTaskCount() const override final { return inner_->GetRunningTaskCount(); }
  void DILIGENT_CALL_TYPE StopThreads() override final { inner_->StopThreads(); }
  bool DILIGENT_CALL_TYPE ProcessTask(Uint32 thread_id, bool wait_for_task) override final {
    return inner_->ProcessTask(thread_id, wait_for_task);
  }

  uint32_t CancelQueued() {
    std::vector<RefCntWeakPtr<IAsyncTask>> tasks;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      tasks.swap(tasks_);
    }
    uint32_t removed = 0;
    for (RefCntWeakPtr<IAsyncTask>& w : tasks)
      if (RefCntAutoPtr<IAsyncTask> t = w.Lock(); t && inner_->RemoveTask(t)) ++removed;
    return removed;
  }

 private:
  RefCntAutoPtr<IThreadPool> inner_;
  std::mutex mutex_;
  std::vector<RefCntWeakPtr<IAsyncTask>> tasks_;
  uint64_t enqueued_ = 0;
};
// The last device's (the pages before the game make one of their own first): held here too, so it outlives that device.
std::mutex g_compile_pool_mutex;
RefCntAutoPtr<CompilePool> g_compile_pool;
}  // namespace

uint32_t CancelQueuedCompiles() {
  RefCntAutoPtr<CompilePool> pool;
  {
    std::lock_guard<std::mutex> lock(g_compile_pool_mutex);
    pool = g_compile_pool;
  }
  return pool ? pool->CancelQueued() : 0;
}

void SetCompileThreadsLow(bool low) {
  std::lock_guard<std::mutex> lock(g_compile_threads_mutex);
  const bool before = CompileThreadsLowNow();
  g_compile_threads_low = low;
  if (CompileThreadsLowNow() == before) return;
  for (uint64_t thread : g_compile_threads) ApplyCompilePriority(thread, CompileThreadsLowNow());
}

void SetCompileThreadsBoost(bool boost) {
  std::lock_guard<std::mutex> lock(g_compile_threads_mutex);
  const bool before = CompileThreadsLowNow();
  g_compile_threads_boost = boost;
  if (CompileThreadsLowNow() == before) return;
  for (uint64_t thread : g_compile_threads) ApplyCompilePriority(thread, CompileThreadsLowNow());
}
}  // namespace native_x_renderer

// opt-linux (14 Dec 2026, a test switch, default unchanged): V-Sync on Linux as FIFO (false) instead of MAILBOX at
// the frame limit (fe8850c88), to measure the pacing of both on the same build.
REXCVAR_DEFINE_BOOL(native_x_renderer_linux_vsync_mailbox, true, "NativeXRenderer",
                    "Linux: V-Sync on is MAILBOX at the frame limit, else FIFO (true, so a hidden window never stalls); "
                    "false: FIFO, each frame shown once at the display's refresh");

REXCVAR_DEFINE_STRING(native_x_renderer_present_mode, "", "NativeXRenderer",
                      "How frames reach the screen (D106, D107): empty = MAILBOX (no tearing, no wait for the "
                      "display), else IMMEDIATE (tearing); \"vsync\" = FIFO, each frame shown once, never torn; "
                      "\"mailbox\" = MAILBOX, else FIFO; \"immediate\" = IMMEDIATE (tearing, or a variable refresh "
                      "rate display following the game), else MAILBOX. FIFO where the driver offers none of them");

// DiligentCore's (diligent_patches/0011, GraphicsEngineVulkan/include/SwapChainVkImpl.hpp, not on the include path):
// the V-Sync state and present modes the next swap chains start with.
namespace Diligent {
void SetSwapChainVkInitialPresentation(bool VSync, const VkPresentModeKHR* pModes, Uint32 NumModes);
}  // namespace Diligent

// DiligentCore's (GraphicsEngineVulkan/include/VulkanUtilities/Debug.hpp, not on the include path): loads the
// VK_EXT_debug_utils functions it names objects with.
namespace VulkanUtilities {
bool SetupDebugUtils(VkInstance instance, VkDebugUtilsMessageSeverityFlagsEXT message_severity,
                     VkDebugUtilsMessageTypeFlagsEXT message_type, uint32_t ignore_message_count,
                     const char* const* ignore_message_names, void* user_data);
}  // namespace VulkanUtilities

namespace native_x_renderer {

using namespace Diligent;

namespace {

// Issue 26: DiligentCore reported that the swap chain could not be made again (OnDiligentMessage).
std::atomic<bool> g_swap_chain_failed{false};

// NXR_TEST_SWAPCHAIN_FAIL=<n> (tests of issue 26): the next n remakes of the swap chain (vkCreateSwapchainKHR with
// oldSwapchain) fail as on the player's PC: the new swap chain is made, which retires the old one, then destroyed, and
// VK_ERROR_INITIALIZATION_FAILED returned. Through volk's pointer, which DiligentCore calls.
// NXR_TEST_SWAPCHAIN_FAIL=after-first: every swap chain after the first fails, remade or new (the player's PC).
PFN_vkCreateSwapchainKHR g_real_create_swapchain = nullptr;
std::atomic<int> g_swapchain_failures_left{0};
std::atomic<int> g_swapchains_made{0};
bool g_fail_after_first = false;
VKAPI_ATTR VkResult VKAPI_CALL FailingCreateSwapchain(VkDevice device, const VkSwapchainCreateInfoKHR* info,
                                                      const VkAllocationCallbacks* allocator, VkSwapchainKHR* out) {
  if (g_fail_after_first && g_swapchains_made.fetch_add(1) > 0) {
    if (info && info->oldSwapchain != VK_NULL_HANDLE) {
      VkSwapchainKHR made = VK_NULL_HANDLE;
      if (g_real_create_swapchain(device, info, allocator, &made) == VK_SUCCESS) vkDestroySwapchainKHR(device, made, allocator);
    }
    REXLOG_WARN("[native_x_renderer] NXR_TEST_SWAPCHAIN_FAIL=after-first: this swap chain fails");
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  if (!g_fail_after_first && info && info->oldSwapchain != VK_NULL_HANDLE && g_swapchain_failures_left.fetch_sub(1) > 0) {
    VkSwapchainKHR made = VK_NULL_HANDLE;
    if (g_real_create_swapchain(device, info, allocator, &made) == VK_SUCCESS) vkDestroySwapchainKHR(device, made, allocator);
    REXLOG_WARN("[native_x_renderer] NXR_TEST_SWAPCHAIN_FAIL: this remake of the swap chain fails");
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  return g_real_create_swapchain(device, info, allocator, out);
}
void InstallSwapChainFailureTest() {
  const char* v = std::getenv("NXR_TEST_SWAPCHAIN_FAIL");
  g_fail_after_first = v && std::strcmp(v, "after-first") == 0;
  const int n = g_fail_after_first ? 1 : v ? std::atoi(v) : 0;
  if (n <= 0 || g_real_create_swapchain || !vkCreateSwapchainKHR) return;
  g_swapchain_failures_left = n;
  g_real_create_swapchain = vkCreateSwapchainKHR;
  vkCreateSwapchainKHR = FailingCreateSwapchain;
  REXLOG_WARN("[native_x_renderer] NXR_TEST_SWAPCHAIN_FAIL: the next {} remakes of the swap chain fail", n);
}

// DiligentCore's messages, in the game's log.
void DILIGENT_CALL_TYPE OnDiligentMessage(DEBUG_MESSAGE_SEVERITY severity, const Char* message, const Char* function,
                                          const Char* file, int line) {
  (void)file, (void)line;
  const char* text = message ? message : "";
  const char* where = function ? function : "";
  switch (severity) {
    case DEBUG_MESSAGE_SEVERITY_INFO: {
      // perf-0486 (29 Nov 2026): an information message that repeats is logged its first 5 times, then at each power of
      // two with its count. With MSAA, "Texture '...' is currently bound as render target and will be unset" came twice
      // a frame for the whole match (issues 85 and 110: 90 of a report's last 260 lines), each line through the log's
      // anonymizer (nine regular expressions) on a PC that was short of CPU already.
      static std::mutex mutex;
      static std::unordered_map<std::string, uint64_t> seen;
      uint64_t n = 0;
      {
        std::lock_guard<std::mutex> lock(mutex);
        if (seen.size() < 512) n = ++seen[std::string(text, strnlen(text, 96))];
      }
      if (n == 0 || n <= 5 || (n & (n - 1)) == 0)
        REXLOG_INFO("[native_x_renderer] DiligentCore: {}{}", text,
                    n > 5 ? fmt::format(" ({} times so far)", n) : std::string());
      break;
    }
    case DEBUG_MESSAGE_SEVERITY_WARNING:
      REXLOG_WARN("[native_x_renderer] DiligentCore: {} ({})", text, where);
      break;
    default:
      REXLOG_ERROR("[native_x_renderer] DiligentCore: {} ({})", text, where);
      // Issue 26: the swap chain could not be made again. DiligentCore throws then, or, in Resize, catches it itself
      // and leaves the swap chain without images: the next use makes a new one first (Device::RebuildSwapChain).
      if (std::strstr(where, "SwapChainVkImpl")) g_swap_chain_failed.store(true);
      break;
  }
}

}  // namespace

namespace {
void InstallRaceCheck(Recorder* recorder, VkDevice device);  // D229 (below)
}  // namespace

#if defined(__APPLE__)
// DiligentCore's volk opens the loader by its bare name, which finds only a loader already loaded. Under SDK v0.10 the
// SDK's own Vulkan presenter loaded it first; under v0.11 nothing does before this renderer, and DiligentCore could not
// load Vulkan.
void* MacVulkanLoader() {
  static void* const loader = []() -> void* {
    char buffer[4096];
    uint32_t size = sizeof(buffer);
    if (_NSGetExecutablePath(buffer, &size) != 0) return nullptr;
    std::error_code ec;
    const std::filesystem::path dir = std::filesystem::canonical(buffer, ec).parent_path() / "vulkan";
    const std::filesystem::path icd = dir / "share" / "vulkan" / "icd.d" / "MoltenVK_icd.json";
    if (std::filesystem::exists(icd, ec)) {
      setenv("VK_DRIVER_FILES", icd.c_str(), 0);
      setenv("VK_ICD_FILENAMES", icd.c_str(), 0);
    }
    // Metal compiles only a few shaders at once unless asked for more, and MoltenVK does not ask: the compile threads
    // then sit waiting on Metal's compiler, and a first start's pipelines took minutes with the cores nearly idle.
    setenv("MVK_CONFIG_SHOULD_MAXIMIZE_CONCURRENT_COMPILATION", "1", 0);
    const std::filesystem::path path = dir / "lib" / "libvulkan.1.dylib";
    void* handle = dlopen(path.c_str(), RTLD_NOW | RTLD_GLOBAL);
    if (!handle)
      REXLOG_WARN("[native_x_renderer] the Vulkan loader beside the program did not load ({}): {}", path.string(),
                  dlerror());
    return handle;
  }();
  return loader;
}
#endif

bool Device::Create(void* native_window, bool half_precision) {
  window_ = native_window;
#if defined(__APPLE__)
  MacVulkanLoader();
#endif
  IEngineFactoryVk* factory = GetEngineFactoryVk();
  if (!factory) {
    REXLOG_ERROR("[native_x_renderer] no DiligentCore Vulkan factory");
    return false;
  }
  factory->SetMessageCallback(OnDiligentMessage);

  EngineVkCreateInfo create_info;
  create_info.EnableValidation = false;
  // D161: the GPU the SDK's provider uses, its vulkan_device: the player's, or the high-performance GPU the game
  // points it at before the provider is made (Battlefield 1943's gpu_preference.cpp, King Kong's choice). An index
  // in vkEnumeratePhysicalDevices' order, which is DiligentCore's too. -1 (automatic, a single GPU or the first one
  // already the best): DiligentCore's own choice, discrete before integrated.
  if (const int32_t vulkan_device = rex::cvar::Query<int32_t>("vulkan_device"); vulkan_device >= 0) {
    create_info.AdapterId = uint32_t(vulkan_device);
    REXLOG_INFO("[native_x_renderer] Vulkan device {} (vulkan_device, D161)", vulkan_device);
  }
  // NXR_DEBUG_NAMES=1 (a bring-up aid): VK_EXT_debug_utils without DiligentCore's validation (which keeps
  // Battlefield 1943 on its start screen), so the Vulkan objects carry their names (shaders: their guest hash) in a
  // RenderDoc capture.
  static const char* const debug_names_extension[] = {VK_EXT_DEBUG_UTILS_EXTENSION_NAME};
  const char* debug_names = std::getenv("NXR_DEBUG_NAMES");
  const bool name_objects = debug_names && *debug_names == '1';
  if (name_objects) {
    create_info.InstanceExtensionCount = 1;
    create_info.ppInstanceExtensionNames = debug_names_extension;
  }
  // NXR_DEVICE_FAULT=1 (a diagnosis aid, D229: the AMD driver lost the device as the storm's clouds first drew, runs
  // fstorm3 to fstorm6): VK_EXT_device_fault, so a lost device's report says why (a page fault and where, or a hang).
  static const char* const fault_extension[] = {VK_EXT_DEVICE_FAULT_EXTENSION_NAME};
  static VkPhysicalDeviceFaultFeaturesEXT fault_features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FAULT_FEATURES_EXT};
  {
    const char* fault = std::getenv("NXR_DEVICE_FAULT");
    fault_report_ = fault && *fault == '1';
  }
  // With it, VK_EXT_device_address_binding_report: every memory bind and unbind with its object's name, kept, so the
  // fault's address can be named (a resource there, or one freed from there).
  static const char* const fault_extensions[] = {fault_extension[0], VK_EXT_DEVICE_ADDRESS_BINDING_REPORT_EXTENSION_NAME,
                                                 VK_AMD_BUFFER_MARKER_EXTENSION_NAME};
  static VkPhysicalDeviceAddressBindingReportFeaturesEXT binding_features{
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ADDRESS_BINDING_REPORT_FEATURES_EXT};
  if (fault_report_) {
    fault_features.deviceFault = VK_TRUE;
    binding_features.reportAddressBinding = VK_TRUE;
    fault_features.pNext = &binding_features;
    create_info.DeviceExtensionCount = 3;
    create_info.ppDeviceExtensionNames = fault_extensions;
    create_info.pDeviceExtensionFeatures = &fault_features;
    create_info.InstanceExtensionCount = 1;  // VK_EXT_debug_utils, for the reports and the objects' names
    create_info.ppInstanceExtensionNames = debug_names_extension;
    REXLOG_INFO("[native_x_renderer] VK_EXT_device_fault and the address binding report asked for (NXR_DEVICE_FAULT)");
  }
  // What guest draws need: independent blending per render target, depth clamp (PA_CL_CLIP_CNTL
  // clip_disable), wireframe (polygon modes), BC textures. Optional ones are used when present.
  create_info.Features.IndependentBlend = DEVICE_FEATURE_STATE_ENABLED;
  create_info.Features.DepthClamp = DEVICE_FEATURE_STATE_OPTIONAL;
  create_info.Features.DepthBiasClamp = DEVICE_FEATURE_STATE_OPTIONAL;
  create_info.Features.WireframeFill = DEVICE_FEATURE_STATE_OPTIONAL;
  create_info.Features.TextureCompressionBC = DEVICE_FEATURE_STATE_OPTIONAL;
  create_info.Features.OcclusionQueries = DEVICE_FEATURE_STATE_OPTIONAL;
  create_info.QueryPoolSizes[QUERY_TYPE_OCCLUSION] = OcclusionQueries::kPoolSize;  // the guest's (D62)
  create_info.Features.DurationQueries = DEVICE_FEATURE_STATE_OPTIONAL;  // GPU time per frame, for the log
  // The duration queries' pool: the frame timer's 32, and with native_x_renderer_gpu_sections the passes' timers
  // (4 a section) and the night pass's; DiligentCore's 256 left too little room (a failed allocation crashed).
  create_info.QueryPoolSizes[QUERY_TYPE_DURATION] = 512;
  // D174: the guest memory mirror as a sparse buffer, its binds signalling a timeline semaphore.
  create_info.Features.SparseResources = DEVICE_FEATURE_STATE_OPTIONAL;
  create_info.Features.NativeFence = DEVICE_FEATURE_STATE_OPTIONAL;
  // Pipelines compile in DiligentCore's thread pool (D28). A few threads: new pipelines come in bursts
  // (a level, a new effect), and the game's own threads need the CPU.
  create_info.Features.AsyncShaderCompilation = DEVICE_FEATURE_STATE_OPTIONAL;
  if (half_precision) create_info.Features.ShaderFloat16 = DEVICE_FEATURE_STATE_OPTIONAL;
  // D135 (was D128's six on 16 threads): all but two hardware threads, below normal priority. A first start compiles
  // every stored pipeline behind the game's setup screen (Battlefield 1943: 1,688, 49 s on six threads with the
  // driver's cache cold); in play the game's threads come first, and a burst of new pipelines still has the idle cores.
  // win-0486: counted from the processors this process may run on (AvailableProcessors), not the whole PC's.
  // D262: whatever was asked (a count saved on another machine too), never more than this machine takes now.
  const int32_t wanted_threads = REXCVAR_GET(native_x_renderer_compile_threads);
  const uint32_t processors = AvailableProcessors();
  const uint32_t limit = CompileThreadLimit();
  uint32_t compile_threads = wanted_threads > 0 ? uint32_t(wanted_threads)
                             : wanted_threads < 0 ? limit
                                                  : std::clamp(processors > 2 ? processors - 2 : 4u, 4u, 16u);
  // D257 (ally-0486): on a power-limited APU (the GPU it draws on is integrated and the system runs on a battery: a
  // Steam Deck, a ROG Ally, a laptop on its own graphics) the automatic count is capped: there the compiling threads
  // share one power budget with the GPU and the game's own threads. Desktops and discrete GPUs keep D135's count.
  const int32_t apu_cap = REXCVAR_GET(native_x_renderer_compile_threads_apu);
  const char* apu_note = "";
  if (wanted_threads == 0 && apu_cap > 0 && uint32_t(apu_cap) < compile_threads &&
      PowerLimitedApu(factory, rex::cvar::Query<int32_t>("vulkan_device"))) {
    compile_threads = uint32_t(apu_cap);
    apu_note = "; D257: an integrated GPU on battery-powered hardware";
  }
  compile_threads = std::min(compile_threads, limit);
  ThreadPoolCreateInfo pool_info;
  pool_info.NumThreads = compile_threads;
  pool_info.OnThreadStarted = [](Uint32) { RegisterCompileThread(); };
  RefCntAutoPtr<CompilePool> compile_pool{MakeNewRCObj<CompilePool>()(CreateThreadPool(pool_info))};
  {
    std::lock_guard<std::mutex> lock(g_compile_pool_mutex);
    g_compile_pool = compile_pool;
  }
  create_info.pAsyncShaderCompilationThreadPool = compile_pool;
  create_info.NumAsyncShaderCompilationThreads = compile_threads;
  REXLOG_INFO("[native_x_renderer] pipelines compile on {} threads (D135{}; this machine takes {} now, D262)",
              compile_threads, apu_note, limit);
  // Every draw maps its constant buffers from the dynamic heap (system, bool/loop and fetch constants:
  // 1.4 KB, plus the float constants its shaders use), with several frames in flight.
  create_info.DynamicHeapSize = uint32_t(std::clamp(REXCVAR_GET(native_x_renderer_dynamic_heap_mb), 8, 1024)) << 20;
  create_info.DynamicHeapPageSize = 1 << 20;
  IDeviceContext* contexts[1] = {};
#if defined(__APPLE__)
  // Apple MetalFX (metalfx.h) takes Metal's own objects: MoltenVK hands out the Metal texture behind an image and the
  // Metal command queue behind a queue through VK_EXT_metal_objects.
  static std::vector<const char*> device_extensions;
  device_extensions.assign(create_info.ppDeviceExtensionNames,
                           create_info.ppDeviceExtensionNames + create_info.DeviceExtensionCount);
  device_extensions.push_back("VK_EXT_metal_objects");
  create_info.ppDeviceExtensionNames = device_extensions.data();
  create_info.DeviceExtensionCount = uint32_t(device_extensions.size());
#endif
  // Intel XeSS as the antialiasing (xess_*), or offered for a live switch to it (native_x_renderer_xess_device, D804):
  // the device made with the extensions it needs (xess.h); made without them when that fails.
  if (rex::cvar::GetFlagByName("native_x_renderer_antialiasing").rfind("xess", 0) == 0 ||
      REXCVAR_GET(native_x_renderer_xess_device)) {
    const EngineVkCreateInfo plain = create_info;
    if (Xess::PrepareDevice(create_info)) {
      factory->CreateDeviceAndContextsVk(create_info, &device_, contexts);
      if (!device_ || !contexts[0]) {
        REXLOG_WARN("[native_x_renderer] XeSS: no Vulkan device with its extensions; made without them (no XeSS)");
        Xess::DeviceFailed();
        device_.Release();
        contexts[0] = nullptr;
        create_info = plain;
      }
    }
  }
  if (!device_) factory->CreateDeviceAndContextsVk(create_info, &device_, contexts);
  context_.Attach(contexts[0]);
  recorder_.Initialize(context_);
  if (!device_ || !context_) {
    REXLOG_ERROR("[native_x_renderer] could not create the Vulkan device");
    return false;
  }
  if (fault_report_) StartBindingReport();
  if (fault_report_) StartMarkers();
  // The guest memory mirror is one 512 MB storage buffer. A device that binds less in one binding (Mesa's lavapipe: 128
  // MB; some mobile GPUs) gets it in 2 or 4 bindings: bound whole, a shader read above the limit crashed in the driver's
  // compiled shader code (the port's Linux client on lavapipe, 25 Nov 2026). Desktop GPUs bind 1 GB or more: unchanged.
  if (const uint32_t range = MaxStorageBufferRange(device_); range < 512u * 1024 * 1024) {
    REXLOG_INFO("[native_x_renderer] this GPU binds at most {} MB of a storage buffer (maxStorageBufferRange): the guest "
                "memory mirror's 512 MB bound in parts of {} MB (the translator's split shared memory)",
                range >> 20, range >= (256u << 20) ? 256 : 128);
  }
  if (const char* race = std::getenv("NXR_RACE_CHECK"); race && *race == '1') {
    RefCntAutoPtr<IRenderDeviceVk> device_vk(device_, IID_RenderDeviceVk);
    InstallRaceCheck(&recorder_, device_vk ? device_vk->GetVkDevice() : VK_NULL_HANDLE);
  }
  if (name_objects && !fault_report_) {
    RefCntAutoPtr<IRenderDeviceVk> device_vk(device_, IID_RenderDeviceVk);
    if (device_vk && VulkanUtilities::SetupDebugUtils(device_vk->GetVkInstance(),
                                                      VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
                                                      VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT, 0, nullptr, nullptr))
      REXLOG_INFO("[native_x_renderer] Vulkan objects are named (NXR_DEBUG_NAMES)");
  }

  FenceDesc fence_desc;
  fence_desc.Name = "NativeXRenderer frames";
  fence_desc.Type = FENCE_TYPE_CPU_WAIT_ONLY;
  device_->CreateFence(fence_desc, &frame_fence_);
  if (!frame_fence_) {
    REXLOG_ERROR("[native_x_renderer] could not create the frame fence");
    return false;
  }

  InstallSwapChainFailureTest();
  if (!CreateSwapChain()) {
    REXLOG_ERROR("[native_x_renderer] could not create the swap chain on the game window");
    return false;
  }

  const auto& adapter = device_->GetAdapterInfo();
  const auto& desc = swap_chain_->GetDesc();
  REXLOG_INFO("[native_x_renderer] Vulkan device on {}; swap chain {}x{}", adapter.Description, desc.Width,
              desc.Height);
  LogIdentity();
  return true;
}

// Rendering plan stage 1b item 1 (5 Dec 2026): one line that says which card, driver and answers a report came from,
// on every platform, read from Vulkan (DiligentCore's line prints NVIDIA 591.44 as "109.160.0"). Worded for the
// report scrubber: no key=/code= words, no four-part dotted numbers, no long letter runs.
void Device::LogIdentity() {
  RefCntAutoPtr<IRenderDeviceVk> device_vk(device_, IID_RenderDeviceVk);
  if (!device_vk) return;
  const VkPhysicalDevice physical = device_vk->GetVkPhysicalDevice();
  VkPhysicalDeviceDriverProperties driver{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
  VkPhysicalDeviceFloatControlsProperties floats{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FLOAT_CONTROLS_PROPERTIES};
  driver.pNext = &floats;
  // D401: the translator's uniform layout needs scalar block layout (diligent_patches/0015 enables it where offered).
  VkPhysicalDeviceScalarBlockLayoutFeatures scalar{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SCALAR_BLOCK_LAYOUT_FEATURES};
  VkPhysicalDeviceFeatures2 features2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
  features2.pNext = &scalar;
  if (vkGetPhysicalDeviceFeatures2) vkGetPhysicalDeviceFeatures2(physical, &features2);
  VkPhysicalDeviceProperties2 props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
  props.pNext = &driver;
  const bool have2 = vkGetPhysicalDeviceProperties2 != nullptr;
  if (have2) vkGetPhysicalDeviceProperties2(physical, &props);
  else vkGetPhysicalDeviceProperties(physical, &props.properties);
  const VkPhysicalDeviceProperties& p = props.properties;
  // The driver's own numbering: NVIDIA 10.8.8.6 bits, Intel on Windows 18.14 bits, the rest Vulkan's.
  const uint32_t v = p.driverVersion;
  std::string version;
  if (p.vendorID == 0x10DE) {
    version = fmt::format("{}.{:02}", (v >> 22) & 0x3FF, (v >> 14) & 0xFF);
  } else if (p.vendorID == 0x8086) {
#ifdef _WIN32
    version = fmt::format("{}.{}", v >> 14, v & 0x3FFF);
#else
    version = fmt::format("{}.{}.{}", VK_API_VERSION_MAJOR(v), VK_API_VERSION_MINOR(v), VK_API_VERSION_PATCH(v));
#endif
  } else {
    version = fmt::format("{}.{}.{}", VK_API_VERSION_MAJOR(v), VK_API_VERSION_MINOR(v), VK_API_VERSION_PATCH(v));
  }
  VkPhysicalDeviceFeatures features{};
  vkGetPhysicalDeviceFeatures(physical, &features);
  VkFormatProperties d24{};
  vkGetPhysicalDeviceFormatProperties(physical, VK_FORMAT_D24_UNORM_S8_UINT, &d24);
  const bool depth24 = (d24.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0;
  const char* vendor = p.vendorID == 0x10DE ? "NVIDIA" : p.vendorID == 0x1002 ? "AMD" : p.vendorID == 0x8086 ? "Intel"
                       : p.vendorID == 0x106B ? "Apple" : p.vendorID == 0x5143 ? "Qualcomm" : "other";
  const char* kind = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? "discrete"
                     : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? "integrated"
                     : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU ? "software" : "other";
  const auto& sparse = p.sparseProperties;
  REXLOG_INFO("[native_x_renderer] identity: card {} {:04X}:{:04X} {} ({}); driver {} '{}' '{}' (id {}); Vulkan {}.{}.{}; "
              "clip distance {}, depth D24S8 {}, sparse binding {} residency {} strict {}, scalar block layout {}; "
              "float controls: preserve NaN/Inf/signed zero 32-bit {}, denormals 32-bit {}",
              vendor, p.vendorID, p.deviceID, p.deviceName, kind, version, have2 ? driver.driverName : "",
              have2 ? driver.driverInfo : "", have2 ? int(driver.driverID) : 0, VK_API_VERSION_MAJOR(p.apiVersion),
              VK_API_VERSION_MINOR(p.apiVersion), VK_API_VERSION_PATCH(p.apiVersion),
              features.shaderClipDistance ? "yes" : "no", depth24 ? "yes" : "no",
              features.sparseBinding ? "yes" : "no", features.sparseResidencyBuffer ? "yes" : "no",
              sparse.residencyNonResidentStrict ? "yes" : "no",
              scalar.scalarBlockLayout ? "yes" : "NO (shaders' uniform layout not promised: D401)",
              have2 && floats.shaderSignedZeroInfNanPreserveFloat32 ? "yes" : "no",
              have2 && floats.shaderDenormPreserveFloat32 ? "preserved" : have2 && floats.shaderDenormFlushToZeroFloat32 ? "flushed" : "unknown");
}

static std::vector<VkPresentModeKHR> PresentModesFor(const std::string& mode, bool vsync_mailbox);
static const char* PresentModeText(const std::string& mode, bool vsync_mailbox);

bool Device::VsyncMailbox() const {
#ifdef _WIN32
  return false;
#else
  return !force_vsync_ && REXCVAR_GET(native_x_renderer_linux_vsync_mailbox);
#endif
}

bool Device::CreateSwapChain() {
  IEngineFactoryVk* factory = GetEngineFactoryVk();
  if (!factory) return false;
  SwapChainDesc swap_chain_desc;
  // The guest's front buffer is 8-bit RGBA, already gamma-corrected by the game: no sRGB conversion
  // on the way out.
  swap_chain_desc.ColorBufferFormat = TEX_FORMAT_RGBA8_UNORM;
  swap_chain_desc.DepthBufferFormat = TEX_FORMAT_UNKNOWN;
  swap_chain_desc.BufferCount = 3;
  if (std::getenv("NXR_FRAME_DUMP")) swap_chain_desc.Usage |= SWAP_CHAIN_USAGE_COPY_SOURCE;  // DumpFrame
#if defined(__APPLE__)
  swap_chain_desc.Usage |= SWAP_CHAIN_USAGE_COPY_SOURCE;  // TakeShot (F12)
#endif
#ifdef _WIN32
  Win32NativeWindow window{static_cast<HWND>(window_)};
#elif defined(__APPLE__)
  // macOS: the SDL window's Metal view; DiligentCore's Vulkan swap chain makes a VkSurface on it through MoltenVK.
  const auto* host = static_cast<const HostWindow*>(window_);
  MacOSNativeWindow window{host->metal_view};
  if (host->pixel_size) swap_chain_desc.Width = host->pixel_size(false), swap_chain_desc.Height = host->pixel_size(true);
#else
  // Linux: Wayland when the window has a Wayland surface, else X11 (Xlib: display and window id).
  const auto* host = static_cast<const HostWindow*>(window_);
  NativeWindow window{};
  window.pDisplay = host->display;
  window.pWaylandSurface = host->wayland_surface;
  window.WindowId = host->x11_window;
  if (host->pixel_size) swap_chain_desc.Width = host->pixel_size(false), swap_chain_desc.Height = host->pixel_size(true);
#endif
  // Issue 26: made with the present mode and the V-Sync it is presented with (Present: V-Sync off, or on after a
  // failure), so the first Present needs no second swap chain. Before, the first one was made with V-Sync and made
  // again at the first Present; a player's PC refused every swap chain after the first on the game window.
  const std::string mode = vsync_fallback_ ? std::string() : WantedPresentMode();
  const std::vector<VkPresentModeKHR> modes = vsync_fallback_ ? std::vector<VkPresentModeKHR>() : PresentModesFor(mode, VsyncMailbox());
  SetSwapChainVkInitialPresentation(vsync_fallback_, modes.empty() ? nullptr : modes.data(), Uint32(modes.size()));
  factory->CreateSwapChainVk(device_, context_, swap_chain_desc, window, &swap_chain_);
  SetSwapChainVkInitialPresentation(true, nullptr, 0);  // DiligentCore's default again
  if (!swap_chain_) return false;
  if (!vsync_fallback_) {
    present_mode_applied_ = true;
    present_mode_ = mode;
    REXLOG_INFO("[native_x_renderer] present mode: {} (the swap chain made with it)", PresentModeText(mode, VsyncMailbox()));
  }
  return true;
}

// Issue 26 (14 Nov 2026, a player's RTX 4090 with six Vulkan overlay layers: OBS twice, Overwolf twice, RivaTuner,
// HudSight): the swap chain made at the start worked, but making it again for the first frame's present mode (the
// V-Sync of its creation off, MAILBOX: oldSwapchain set) failed with VK_ERROR_INITIALIZATION_FAILED. DiligentCore threw
// out of Present on the renderer's thread and the game closed, at the shaders page of a first start, every start. A
// failure now costs a frame: the swap chain is made again from nothing, as the one at the start was, and V-Sync stays
// on (Present(1): no present mode change, which would make it again with oldSwapchain).
bool Device::RebuildSwapChain(const char* where, const char* what) {
  if (what && std::strstr(what, "DEVICE_LOST")) ReportFault();
  ++rebuilds_;
  diag::NoteSwapChainRebuild();
  g_swap_chain_failed.store(false);
  if (!vsync_fallback_ || rebuilds_ <= 5) {
    REXLOG_ERROR("[native_x_renderer] the swap chain failed while {} ({}): made again from nothing, with V-Sync from "
                 "now on (time {})",
                 where, what ? what : "", rebuilds_);
  }
  vsync_fallback_ = true;
  if (RemakeSwapChain()) {
    const auto& desc = swap_chain_->GetDesc();
    REXLOG_INFO("[native_x_renderer] a new swap chain {}x{} (V-Sync)", desc.Width, desc.Height);
    return true;
  }
  REXLOG_ERROR("[native_x_renderer] no new swap chain could be made on the game window");
  return false;
}

// D229: the race check (NXR_RACE_CHECK; device.h).
namespace {
Recorder* g_race_recorder = nullptr;
std::atomic<VkCommandBuffer> g_recorder_cmd{VK_NULL_HANDLE};
std::atomic<bool> g_race_probe{false};
std::atomic<uint64_t> g_race_count{0};
std::mutex g_race_mutex;
std::vector<uint64_t> g_race_seen;

std::string RaceStack() {
  std::string out;
#if defined(_WIN32)
  void* frames[28] = {};
  const USHORT n = CaptureStackBackTrace(2, 28, frames, nullptr);
  for (USHORT i = 0; i < n; ++i) {
    HMODULE module = nullptr;
    char name[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<LPCSTR>(frames[i]), &module) &&
        module) {
      GetModuleFileNameA(module, name, MAX_PATH);
    }
    const char* base = std::strrchr(name, '\\');
    out += fmt::format("{}{}+0x{:X}", out.empty() ? "" : " ", base ? base + 1 : name,
                       uint64_t(reinterpret_cast<uintptr_t>(frames[i]) - reinterpret_cast<uintptr_t>(module)));
  }
#endif
  return out;
}

// True to pass the command on.
bool RaceCheck(VkCommandBuffer cb, const char* what) {
  Recorder* r = g_race_recorder;
  if (!r || !r->threaded()) return true;
  if (r->OnThread()) {
    g_recorder_cmd.store(cb, std::memory_order_relaxed);
    return true;
  }
  if (cb != g_recorder_cmd.load(std::memory_order_relaxed) || r->Idle()) return true;
  const uint64_t count = ++g_race_count;
  const bool probe = g_race_probe.load(std::memory_order_acquire);
  uint64_t hash = 1469598103934665603ull;
#if defined(_WIN32)
  void* frames[28] = {};
  const USHORT n = CaptureStackBackTrace(1, 28, frames, nullptr);
  for (USHORT i = 0; i < n; ++i) hash = (hash ^ uint64_t(reinterpret_cast<uintptr_t>(frames[i]))) * 1099511628211ull;
#endif
  bool fresh = false;
  {
    std::lock_guard<std::mutex> lock(g_race_mutex);
    if (g_race_seen.size() < 32 && std::find(g_race_seen.begin(), g_race_seen.end(), hash) == g_race_seen.end()) {
      g_race_seen.push_back(hash);
      fresh = true;
    }
  }
  if (fresh)
    REXLOG_ERROR("[native_x_renderer] RACE{} ({}, #{}): a thread recorded into the recorder's command buffer while the "
                 "recorder had work in hand; stack: {}",
                 probe ? " (the self-test's, made on purpose)" : "", what, count, RaceStack());
  return !probe;
}

// D229, widened: Vulkan's external synchronisation. A queue, a command pool (and the command buffers from it), a
// command buffer, a descriptor pool and a descriptor set may each be used by one thread at a time; two threads in calls
// on the same one at once is a race, logged with both threads' names and this one's stack. Every call is also counted
// by its thread and kind (the threads that touch Vulkan, logged every 30 s and at a fault).
enum GuardKind { kGuardCmdBuffer, kGuardCmdPool, kGuardQueue, kGuardDescPool, kGuardDescSet, kGuardKinds };
constexpr const char* kGuardNames[kGuardKinds] = {"command buffer", "command pool", "queue", "descriptor pool",
                                                  "descriptor set"};
struct GuardOwner {
  uint32_t thread = 0;
  int depth = 0;
  const char* what = nullptr;
};
struct ThreadCounts {
  std::string name;
  uint64_t calls[kGuardKinds] = {};
};
std::mutex g_guard_mutex;
std::unordered_map<uint64_t, GuardOwner> g_guard;
std::unordered_map<uint64_t, uint64_t> g_cmd_pool;  // command buffer -> its pool
std::unordered_map<uint32_t, ThreadCounts> g_thread_counts;
std::atomic<uint64_t> g_guard_races{0};
std::chrono::steady_clock::time_point g_inventory_at{};

uint32_t ThisThread() {
#if defined(_WIN32)
  return uint32_t(GetCurrentThreadId());
#else
  return uint32_t(std::hash<std::thread::id>{}(std::this_thread::get_id()));
#endif
}
std::string ThreadName(uint32_t id) {
#if defined(_WIN32)
  if (HANDLE h = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, DWORD(id))) {
    PWSTR wide = nullptr;
    std::string out;
    if (SUCCEEDED(GetThreadDescription(h, &wide)) && wide) {
      for (const wchar_t* c = wide; *c; ++c) out += *c < 128 ? char(*c) : '?';
      LocalFree(wide);
    }
    CloseHandle(h);
    if (!out.empty()) return out;
  }
#endif
  return "unnamed";
}
template <typename H>
uint64_t GuardKey(GuardKind kind, H handle) {
  return (uint64_t(reinterpret_cast<uintptr_t>(handle)) << 3) | uint64_t(kind);
}
std::string InventoryLine() {  // (the guard's mutex held)
  std::string out;
  for (const auto& [id, t] : g_thread_counts)
    out += fmt::format("{}{} \"{}\": {} cmd, {} cmd pool, {} queue, {} desc pool, {} desc set", out.empty() ? "" : "; ",
                       id, t.name, t.calls[kGuardCmdBuffer], t.calls[kGuardCmdPool], t.calls[kGuardQueue],
                       t.calls[kGuardDescPool], t.calls[kGuardDescSet]);
  return out;
}
// True if this thread now holds it (false: another thread was in a call on it: logged).
bool GuardEnter(uint64_t key, GuardKind kind, const char* what) {
  const uint32_t me = ThisThread();
  uint32_t other = 0;
  const char* other_what = nullptr;
  std::string inventory;
  {
    std::lock_guard<std::mutex> lock(g_guard_mutex);
    ThreadCounts& counts = g_thread_counts[me];
    if (counts.name.empty()) counts.name = ThreadName(me);
    ++counts.calls[kind];
    const auto now = std::chrono::steady_clock::now();
    if (now - g_inventory_at > std::chrono::seconds(30)) {
      g_inventory_at = now;
      inventory = InventoryLine();
    }
    GuardOwner& o = g_guard[key];
    if (o.depth == 0 || o.thread == me) {
      o.thread = me, ++o.depth, o.what = what;
    } else {
      other = o.thread, other_what = o.what;
    }
  }
  if (!inventory.empty())
    REXLOG_INFO("[native_x_renderer] race check: the threads in Vulkan calls so far: {}", inventory);
  if (!other) return true;
  const uint64_t count = ++g_guard_races;
  uint64_t hash = 1469598103934665603ull ^ uint64_t(kind);
#if defined(_WIN32)
  void* frames[28] = {};
  const USHORT n = CaptureStackBackTrace(1, 28, frames, nullptr);
  for (USHORT i = 0; i < n; ++i) hash = (hash ^ uint64_t(reinterpret_cast<uintptr_t>(frames[i]))) * 1099511628211ull;
#endif
  bool fresh = false;
  {
    std::lock_guard<std::mutex> lock(g_race_mutex);
    if (g_race_seen.size() < 64 && std::find(g_race_seen.begin(), g_race_seen.end(), hash) == g_race_seen.end()) {
      g_race_seen.push_back(hash);
      fresh = true;
    }
  }
  if (fresh)
    REXLOG_ERROR("[native_x_renderer] RACE on a {} (#{}): {} on thread {} \"{}\" while thread {} \"{}\" was in {}; "
                 "stack: {}",
                 kGuardNames[kind], count, what, me, ThreadName(me), other, ThreadName(other),
                 other_what ? other_what : "?", RaceStack());
  return false;
}
void GuardExit(uint64_t key, bool held) {
  if (!held) return;
  std::lock_guard<std::mutex> lock(g_guard_mutex);
  auto it = g_guard.find(key);
  if (it != g_guard.end() && --it->second.depth <= 0) g_guard.erase(it);
}
uint64_t PoolOf(VkCommandBuffer cb) {
  std::lock_guard<std::mutex> lock(g_guard_mutex);
  auto it = g_cmd_pool.find(uint64_t(reinterpret_cast<uintptr_t>(cb)));
  return it == g_cmd_pool.end() ? 0 : it->second;
}

// Calls on a command buffer: the recorder's rule (RaceCheck), then the buffer and its pool held for the call.
template <int I, typename R, typename... A>
struct CmdHook {
  static inline R(VKAPI_PTR* real)(VkCommandBuffer, A...) = nullptr;
  static inline const char* name = nullptr;
  static R VKAPI_PTR Call(VkCommandBuffer cb, A... a) {
    if (!RaceCheck(cb, name)) {
      if constexpr (std::is_void_v<R>) return;
      else return R{};
    }
    const uint64_t buffer_key = GuardKey(kGuardCmdBuffer, cb);
    const uint64_t pool = PoolOf(cb);
    const uint64_t pool_key = (pool << 3) | uint64_t(kGuardCmdPool);
    const bool held_buffer = GuardEnter(buffer_key, kGuardCmdBuffer, name);
    const bool held_pool = pool ? GuardEnter(pool_key, kGuardCmdPool, name) : false;
    if constexpr (std::is_void_v<R>) {
      real(cb, a...);
      GuardExit(pool_key, held_pool), GuardExit(buffer_key, held_buffer);
    } else {
      R r = real(cb, a...);
      GuardExit(pool_key, held_pool), GuardExit(buffer_key, held_buffer);
      return r;
    }
  }
};
template <int I, typename R, typename... A>
int Hook(R(VKAPI_PTR*& fn)(VkCommandBuffer, A...), const char* name) {
  if (!fn) return 0;
  CmdHook<I, R, A...>::real = fn;
  CmdHook<I, R, A...>::name = name;
  fn = &CmdHook<I, R, A...>::Call;
  return 1;
}
#define NXR_HOOK(fn) Hook<__COUNTER__>(fn, #fn)

// Calls on a queue: the queue held for the call.
template <int I, typename R, typename... A>
struct QueueHook {
  static inline R(VKAPI_PTR* real)(VkQueue, A...) = nullptr;
  static inline const char* name = nullptr;
  static R VKAPI_PTR Call(VkQueue q, A... a) {
    const uint64_t key = GuardKey(kGuardQueue, q);
    const bool held = GuardEnter(key, kGuardQueue, name);
    R r = real(q, a...);
    GuardExit(key, held);
    return r;
  }
};
template <int I, typename R, typename... A>
int HookQueue(R(VKAPI_PTR*& fn)(VkQueue, A...), const char* name) {
  if (!fn) return 0;
  QueueHook<I, R, A...>::real = fn;
  QueueHook<I, R, A...>::name = name;
  fn = &QueueHook<I, R, A...>::Call;
  return 1;
}
#define NXR_HOOK_QUEUE(fn) HookQueue<__COUNTER__>(fn, #fn)

// D229, widened again: descriptor sets' lifetimes. Each set's pool; the sets each command buffer binds (from its
// begin); each submission's fence and the sets of its command buffers. A pool reset or destroyed, or sets freed, while
// a submission the GPU has not finished (its fence not signalled) or a command buffer not yet submitted uses them, is
// a race (the GPU would read descriptors that are gone), logged with this thread's stack.
struct Flight {
  VkFence fence = VK_NULL_HANDLE;
  std::vector<uint64_t> pools;
  std::vector<VkDescriptorSet> sets;
  std::unordered_set<uint64_t> objects;  // the views and buffers (low bit set) its command buffers use
};
std::unordered_map<uint64_t, std::unordered_set<uint64_t>> g_cmd_objects;  // command buffer -> what it uses
std::atomic<uint64_t> g_inflight_destroys{0};
VkDevice g_vk_device = VK_NULL_HANDLE;
std::unordered_map<uint64_t, uint64_t> g_set_pool;                       // set -> its pool
std::unordered_map<uint64_t, std::vector<VkDescriptorSet>> g_cmd_sets;  // command buffer -> the sets it binds
std::vector<Flight> g_flights;
std::atomic<uint64_t> g_lifetime_races{0}, g_lifetime_checks{0};
PFN_vkCmdBindDescriptorSets g_next_bind_sets = nullptr;
PFN_vkBeginCommandBuffer g_next_begin = nullptr;
PFN_vkResetCommandBuffer g_next_reset_cb = nullptr;
PFN_vkQueueSubmit g_next_submit = nullptr;
PFN_vkDestroyDescriptorPool g_real_destroy_desc_pool = nullptr;
PFN_vkResetFences g_real_reset_fences = nullptr;
PFN_vkDestroyFence g_real_destroy_fence = nullptr;
std::atomic<uint64_t> g_fences_reset{0};

uint64_t H(const void* h) { return uint64_t(reinterpret_cast<uintptr_t>(h)); }

// The sets freed or reset (not since allocated again), the image views and buffers destroyed (not since made again),
// and the views and buffers each set was written with (a buffer's handle with its low bit set): a set no longer
// allocated, or one written with a view or buffer since destroyed, bound in a command buffer; or a destroyed view or
// buffer written into a set; each is a race (the GPU would read what is gone).
std::unordered_set<uint64_t> g_dead_sets, g_dead_objects;
std::unordered_map<uint64_t, std::vector<uint64_t>> g_pool_sets;
std::unordered_map<uint64_t, std::vector<std::pair<uint32_t, uint64_t>>> g_set_objects;  // set -> (binding << 16 | element, object)
std::atomic<uint64_t> g_stale_races{0};
PFN_vkCreateImageView g_real_create_view = nullptr;
PFN_vkDestroyImageView g_real_destroy_view = nullptr;
PFN_vkCreateBuffer g_real_create_buffer = nullptr;
PFN_vkDestroyBuffer g_real_destroy_buffer = nullptr;
// Attachments: each framebuffer's views, each view's image; the images destroyed (a view whose image is gone is dead).
std::unordered_map<uint64_t, std::vector<uint64_t>> g_framebuffer_views;
std::unordered_map<uint64_t, uint64_t> g_view_image;
std::unordered_set<uint64_t> g_dead_images;
PFN_vkCreateFramebuffer g_real_create_framebuffer = nullptr;
PFN_vkDestroyFramebuffer g_real_destroy_framebuffer = nullptr;
PFN_vkDestroyImage g_real_destroy_image = nullptr;
PFN_vkCmdBeginRenderPass g_next_begin_pass = nullptr;
PFN_vkCmdBeginRendering g_next_begin_rendering = nullptr;
PFN_vkCmdBeginRenderingKHR g_next_begin_rendering_khr = nullptr;
// (The guard's mutex held.) Why the view is dead, or empty.
std::string ViewDead(uint64_t view) {
  if (g_dead_objects.count(view)) return "destroyed";
  auto it = g_view_image.find(view);
  if (it != g_view_image.end() && g_dead_images.count(it->second)) return fmt::format("its image 0x{:X} destroyed", it->second);
  return {};
}

void ReportStale(const std::string& text) {
  const uint64_t count = ++g_stale_races;
  uint64_t hash = 0xC2B2AE3D27D4EB4Full;
#if defined(_WIN32)
  void* frames[28] = {};
  const USHORT k = CaptureStackBackTrace(1, 28, frames, nullptr);
  for (USHORT i = 0; i < k; ++i) hash = (hash ^ uint64_t(reinterpret_cast<uintptr_t>(frames[i]))) * 1099511628211ull;
#endif
  bool fresh = false;
  {
    std::lock_guard<std::mutex> lock(g_race_mutex);
    if (g_race_seen.size() < 96 && std::find(g_race_seen.begin(), g_race_seen.end(), hash) == g_race_seen.end()) {
      g_race_seen.push_back(hash);
      fresh = true;
    }
  }
  if (fresh)
    REXLOG_ERROR("[native_x_renderer] RACE, a dead object (#{}): {}; thread {} \"{}\"; stack: {}", count, text,
                 ThisThread(), ThreadName(ThisThread()), RaceStack());
}
// (The guard's mutex held.)
void SetDead(uint64_t set) {
  g_dead_sets.insert(set);
  g_set_objects.erase(set);
}

void VKAPI_PTR BindSets(VkCommandBuffer cb, VkPipelineBindPoint point, VkPipelineLayout layout, uint32_t first,
                        uint32_t count, const VkDescriptorSet* sets, uint32_t dyn_count, const uint32_t* dyn) {
  std::string stale;
  {
    std::lock_guard<std::mutex> lock(g_guard_mutex);
    auto& list = g_cmd_sets[H(cb)];
    for (uint32_t i = 0; i < count; ++i) {
      if (!sets[i]) continue;
      if (list.empty() || list.back() != sets[i]) list.push_back(sets[i]);
      if (auto so = g_set_objects.find(H(sets[i])); so != g_set_objects.end()) {
        auto& used = g_cmd_objects[H(cb)];
        for (const auto& [slot, o] : so->second) used.insert(o);
      }
      if (stale.empty() && g_dead_sets.count(H(sets[i])))
        stale = fmt::format("vkCmdBindDescriptorSets bound set 0x{:X} (set {}), which was freed or its pool reset",
                            H(sets[i]), first + i);
      if (stale.empty())
        if (auto it = g_set_objects.find(H(sets[i])); it != g_set_objects.end())
          for (const auto& [slot, o] : it->second)
            if (g_dead_objects.count(o) || (!(o & 1) && !ViewDead(o).empty())) {
              stale = fmt::format("vkCmdBindDescriptorSets bound set 0x{:X} (set {}), written with {} 0x{:X} since "
                                  "destroyed",
                                  H(sets[i]), first + i, (o & 1) ? "buffer" : "image view", o & ~uint64_t(1));
              break;
            }
    }
  }
  if (!stale.empty()) ReportStale(stale);
  g_next_bind_sets(cb, point, layout, first, count, sets, dyn_count, dyn);
}
VkResult VKAPI_PTR BeginCb(VkCommandBuffer cb, const VkCommandBufferBeginInfo* info) {
  {
    std::lock_guard<std::mutex> lock(g_guard_mutex);
    g_cmd_sets[H(cb)].clear();
    g_cmd_objects[H(cb)].clear();
  }
  return g_next_begin(cb, info);
}
VkResult VKAPI_PTR ResetCb(VkCommandBuffer cb, VkCommandBufferResetFlags flags) {
  {
    std::lock_guard<std::mutex> lock(g_guard_mutex);
    g_cmd_sets[H(cb)].clear();
    g_cmd_objects[H(cb)].clear();
  }
  return g_next_reset_cb(cb, flags);
}
VkResult VKAPI_PTR SubmitQueue(VkQueue q, uint32_t n, const VkSubmitInfo* submits, VkFence fence) {
  {
    std::lock_guard<std::mutex> lock(g_guard_mutex);
    // A fence is used again only once it was signalled: what it guarded before is done.
    if (fence)
      std::erase_if(g_flights, [fence](const Flight& f) { return f.fence == fence; });
    Flight flight;
    flight.fence = fence;
    for (uint32_t i = 0; i < n; ++i)
      for (uint32_t c = 0; c < submits[i].commandBufferCount; ++c) {
        auto it = g_cmd_sets.find(H(submits[i].pCommandBuffers[c]));
        if (it == g_cmd_sets.end()) continue;
        for (VkDescriptorSet set : it->second) {
          flight.sets.push_back(set);
          auto pool = g_set_pool.find(H(set));
          if (pool != g_set_pool.end() &&
              std::find(flight.pools.begin(), flight.pools.end(), pool->second) == flight.pools.end())
            flight.pools.push_back(pool->second);
        }
        it->second.clear();  // (submitted: followed by its fence from now on)
      }
    for (uint32_t i = 0; i < n; ++i)
      for (uint32_t c = 0; c < submits[i].commandBufferCount; ++c) {
        auto it = g_cmd_objects.find(H(submits[i].pCommandBuffers[c]));
        if (it == g_cmd_objects.end()) continue;
        flight.objects.insert(it->second.begin(), it->second.end());
        it->second.clear();
      }
    if (!flight.sets.empty() || !flight.objects.empty()) {
      if (fence) g_flights.push_back(std::move(flight));
      // (No fence: nothing to tell when it is done; such submissions are counted, not followed.)
    }
  }
  return g_next_submit(q, n, submits, fence);
}

// Whether `pool` (or, with `sets`, those of its sets) is in use by unfinished work; logs it if so.
void CheckSetsInUse(uint64_t pool, const VkDescriptorSet* sets, uint32_t n, const char* what) {
  ++g_lifetime_checks;
  std::string where;
  {
    std::lock_guard<std::mutex> lock(g_guard_mutex);
    // Done submissions dropped.
    std::erase_if(g_flights, [](const Flight& f) {
      return !f.fence || !vkGetFenceStatus || vkGetFenceStatus(g_vk_device, f.fence) == VK_SUCCESS;
    });
    auto uses = [&](const std::vector<VkDescriptorSet>& list) -> bool {
      for (VkDescriptorSet set : list) {
        if (sets) {
          for (uint32_t i = 0; i < n; ++i)
            if (sets[i] == set) return true;
        } else {
          auto it = g_set_pool.find(H(set));
          if (it != g_set_pool.end() && it->second == pool) return true;
        }
      }
      return false;
    };
    for (const Flight& f : g_flights) {
      if (std::find(f.pools.begin(), f.pools.end(), pool) == f.pools.end()) continue;
      if (uses(f.sets)) {
        where = fmt::format("a submission not yet finished by the GPU (fence 0x{:X}; {} in flight)", H(f.fence),
                            g_flights.size());
        break;
      }
    }
    if (where.empty())
      for (const auto& [cb, list] : g_cmd_sets)
        if (!list.empty() && uses(list)) {
          where = fmt::format("command buffer 0x{:X}, recorded and not yet submitted", cb);
          break;
        }
  }
  if (where.empty()) return;
  const uint64_t count = ++g_lifetime_races;
  uint64_t hash = 0x9E3779B97F4A7C15ull;
#if defined(_WIN32)
  void* frames[28] = {};
  const USHORT k = CaptureStackBackTrace(1, 28, frames, nullptr);
  for (USHORT i = 0; i < k; ++i) hash = (hash ^ uint64_t(reinterpret_cast<uintptr_t>(frames[i]))) * 1099511628211ull;
#endif
  bool fresh = false;
  {
    std::lock_guard<std::mutex> lock(g_race_mutex);
    if (g_race_seen.size() < 64 && std::find(g_race_seen.begin(), g_race_seen.end(), hash) == g_race_seen.end()) {
      g_race_seen.push_back(hash);
      fresh = true;
    }
  }
  if (fresh)
    REXLOG_ERROR("[native_x_renderer] RACE, a descriptor set's lifetime (#{}): {} on pool 0x{:X} while {} uses its "
                 "sets; thread {} \"{}\"; stack: {}",
                 count, what, pool, where, ThisThread(), ThreadName(ThisThread()), RaceStack());
}
// A fence reset or destroyed was signalled (Vulkan forbids it while its submission is pending): what it guarded is
// done. (DiligentCore resets its fences as it takes them back, long before it uses them again: without this, a done
// submission's fence read as unsignalled.)
void ForgetFences(uint32_t n, const VkFence* fences) {
  std::lock_guard<std::mutex> lock(g_guard_mutex);
  for (uint32_t i = 0; i < n; ++i) {
    const VkFence f = fences[i];
    std::erase_if(g_flights, [f](const Flight& x) { return x.fence == f; });
  }
}
VkResult VKAPI_PTR ResetFences(VkDevice d, uint32_t n, const VkFence* fences) {
  ForgetFences(n, fences);
  g_fences_reset += n;
  return g_real_reset_fences(d, n, fences);
}
void VKAPI_PTR DestroyFence(VkDevice d, VkFence fence, const VkAllocationCallbacks* alloc) {
  if (fence) ForgetFences(1, &fence);
  g_real_destroy_fence(d, fence, alloc);
}
void VKAPI_PTR DestroyDescPool(VkDevice d, VkDescriptorPool pool, const VkAllocationCallbacks* alloc) {
  CheckSetsInUse(H(pool), nullptr, 0, "vkDestroyDescriptorPool");
  g_real_destroy_desc_pool(d, pool, alloc);
}

// Calls on pools and sets (the device first): each with its own key.
PFN_vkAllocateCommandBuffers g_real_alloc_cmd = nullptr;
PFN_vkFreeCommandBuffers g_real_free_cmd = nullptr;
PFN_vkResetCommandPool g_real_reset_cmd_pool = nullptr;
PFN_vkAllocateDescriptorSets g_real_alloc_sets = nullptr;
PFN_vkFreeDescriptorSets g_real_free_sets = nullptr;
PFN_vkResetDescriptorPool g_real_reset_desc_pool = nullptr;
PFN_vkUpdateDescriptorSets g_real_update_sets = nullptr;
VkResult VKAPI_PTR AllocCmd(VkDevice d, const VkCommandBufferAllocateInfo* info, VkCommandBuffer* out) {
  const uint64_t key = GuardKey(kGuardCmdPool, info->commandPool);
  const bool held = GuardEnter(key, kGuardCmdPool, "vkAllocateCommandBuffers");
  const VkResult r = g_real_alloc_cmd(d, info, out);
  if (r == VK_SUCCESS) {
    std::lock_guard<std::mutex> lock(g_guard_mutex);
    for (uint32_t i = 0; i < info->commandBufferCount; ++i)
      g_cmd_pool[uint64_t(reinterpret_cast<uintptr_t>(out[i]))] = uint64_t(reinterpret_cast<uintptr_t>(info->commandPool));
  }
  GuardExit(key, held);
  return r;
}
void VKAPI_PTR FreeCmd(VkDevice d, VkCommandPool pool, uint32_t n, const VkCommandBuffer* cbs) {
  const uint64_t key = GuardKey(kGuardCmdPool, pool);
  const bool held = GuardEnter(key, kGuardCmdPool, "vkFreeCommandBuffers");
  {
    std::lock_guard<std::mutex> lock(g_guard_mutex);
    for (uint32_t i = 0; i < n; ++i) g_cmd_pool.erase(uint64_t(reinterpret_cast<uintptr_t>(cbs[i])));
  }
  g_real_free_cmd(d, pool, n, cbs);
  GuardExit(key, held);
}
VkResult VKAPI_PTR ResetCmdPool(VkDevice d, VkCommandPool pool, VkCommandPoolResetFlags flags) {
  const uint64_t key = GuardKey(kGuardCmdPool, pool);
  const bool held = GuardEnter(key, kGuardCmdPool, "vkResetCommandPool");
  const VkResult r = g_real_reset_cmd_pool(d, pool, flags);
  GuardExit(key, held);
  return r;
}
VkResult VKAPI_PTR AllocSets(VkDevice d, const VkDescriptorSetAllocateInfo* info, VkDescriptorSet* out) {
  const uint64_t key = GuardKey(kGuardDescPool, info->descriptorPool);
  const bool held = GuardEnter(key, kGuardDescPool, "vkAllocateDescriptorSets");
  const VkResult r = g_real_alloc_sets(d, info, out);
  if (r == VK_SUCCESS) {
    std::lock_guard<std::mutex> lock(g_guard_mutex);
    for (uint32_t i = 0; i < info->descriptorSetCount; ++i) {
      const uint64_t set = uint64_t(reinterpret_cast<uintptr_t>(out[i]));
      g_set_pool[set] = uint64_t(reinterpret_cast<uintptr_t>(info->descriptorPool));
      g_dead_sets.erase(set);
      g_set_objects.erase(set);
      g_pool_sets[uint64_t(reinterpret_cast<uintptr_t>(info->descriptorPool))].push_back(set);
    }
  }
  GuardExit(key, held);
  return r;
}
VkResult VKAPI_PTR FreeSets(VkDevice d, VkDescriptorPool pool, uint32_t n, const VkDescriptorSet* sets) {
  const uint64_t key = GuardKey(kGuardDescPool, pool);
  const bool held = GuardEnter(key, kGuardDescPool, "vkFreeDescriptorSets");
  CheckSetsInUse(uint64_t(reinterpret_cast<uintptr_t>(pool)), sets, n, "vkFreeDescriptorSets");
  {
    std::lock_guard<std::mutex> lock(g_guard_mutex);
    for (uint32_t i = 0; i < n; ++i)
      if (sets[i]) SetDead(H(sets[i]));
  }
  const VkResult r = g_real_free_sets(d, pool, n, sets);
  GuardExit(key, held);
  return r;
}
VkResult VKAPI_PTR ResetDescPool(VkDevice d, VkDescriptorPool pool, VkDescriptorPoolResetFlags flags) {
  const uint64_t key = GuardKey(kGuardDescPool, pool);
  const bool held = GuardEnter(key, kGuardDescPool, "vkResetDescriptorPool");
  CheckSetsInUse(uint64_t(reinterpret_cast<uintptr_t>(pool)), nullptr, 0, "vkResetDescriptorPool");
  {
    std::lock_guard<std::mutex> lock(g_guard_mutex);
    auto it = g_pool_sets.find(H(pool));
    if (it != g_pool_sets.end()) {
      for (uint64_t set : it->second) SetDead(set);
      it->second.clear();
    }
  }
  const VkResult r = g_real_reset_desc_pool(d, pool, flags);
  GuardExit(key, held);
  return r;
}
void VKAPI_PTR UpdateSets(VkDevice d, uint32_t nw, const VkWriteDescriptorSet* w, uint32_t nc, const VkCopyDescriptorSet* c) {
  const VkDescriptorSet set = nw ? w[0].dstSet : nc ? c[0].dstSet : VK_NULL_HANDLE;
  const uint64_t key = GuardKey(kGuardDescSet, set);
  const bool held = set ? GuardEnter(key, kGuardDescSet, "vkUpdateDescriptorSets") : false;
  std::string stale;
  {
    std::lock_guard<std::mutex> lock(g_guard_mutex);
    for (uint32_t i = 0; i < nw; ++i) {
      auto& objects = g_set_objects[H(w[i].dstSet)];
      if (stale.empty() && g_dead_sets.count(H(w[i].dstSet)))
        stale = fmt::format("vkUpdateDescriptorSets wrote set 0x{:X}, which was freed or its pool reset", H(w[i].dstSet));
      for (uint32_t j = 0; j < w[i].descriptorCount; ++j) {
        uint64_t o = 0;
        switch (w[i].descriptorType) {
          case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
          case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
          case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:
          case VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT:
            if (w[i].pImageInfo) o = H(w[i].pImageInfo[j].imageView);
            break;
          case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
          case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:
          case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC:
          case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC:
            if (w[i].pBufferInfo && w[i].pBufferInfo[j].buffer) o = H(w[i].pBufferInfo[j].buffer) | 1;
            break;
          default:
            break;
        }
        if (!o) continue;
        if (stale.empty() && g_dead_objects.count(o))
          stale = fmt::format("vkUpdateDescriptorSets wrote {} 0x{:X}, already destroyed, into set 0x{:X}",
                              (o & 1) ? "buffer" : "image view", o & ~uint64_t(1), H(w[i].dstSet));
        const uint32_t slot = (w[i].dstBinding << 16) | (w[i].dstArrayElement + j);
        auto at = std::find_if(objects.begin(), objects.end(), [slot](const auto& x) { return x.first == slot; });
        if (at != objects.end()) at->second = o;
        else if (objects.size() < 256) objects.emplace_back(slot, o);
      }
    }
  }
  if (!stale.empty()) ReportStale(stale);
  g_real_update_sets(d, nw, w, nc, c);
  GuardExit(key, held);
}
// A view, buffer (low bit set) or image (`image`: its views) destroyed while a submission the GPU has not finished, or a
// command buffer not yet submitted, uses it: logged.
void CheckObjectInUse(uint64_t object, uint64_t image, const char* what) {
  std::string where;
  {
    std::lock_guard<std::mutex> lock(g_guard_mutex);
    std::erase_if(g_flights, [](const Flight& f) {
      return !f.fence || !vkGetFenceStatus || vkGetFenceStatus(g_vk_device, f.fence) == VK_SUCCESS;
    });
    auto uses = [&](const std::unordered_set<uint64_t>& objects) -> uint64_t {
      if (object) return objects.count(object) ? object : 0;
      for (uint64_t o : objects)
        if (!(o & 1))
          if (auto it = g_view_image.find(o); it != g_view_image.end() && it->second == image) return o;
      return 0;
    };
    for (const Flight& f : g_flights)
      if (const uint64_t o = uses(f.objects)) {
        where = fmt::format("a submission not yet finished by the GPU (fence 0x{:X}; {} in flight) uses {} 0x{:X}",
                            H(f.fence), g_flights.size(), (o & 1) ? "buffer" : "view", o & ~uint64_t(1));
        break;
      }
    if (where.empty())
      for (const auto& [cb, objects] : g_cmd_objects)
        if (const uint64_t o = uses(objects)) {
          where = fmt::format("command buffer 0x{:X}, recorded and not yet submitted, uses {} 0x{:X}", cb,
                              (o & 1) ? "buffer" : "view", o & ~uint64_t(1));
          break;
        }
  }
  if (where.empty()) return;
  ++g_inflight_destroys;
  ReportStale(fmt::format("{} of {} 0x{:X} while {}", what, image ? "image" : (object & 1) ? "buffer" : "view",
                          image ? image : object & ~uint64_t(1), where));
}
VkResult VKAPI_PTR CreateView(VkDevice d, const VkImageViewCreateInfo* info, const VkAllocationCallbacks* a, VkImageView* out) {
  const VkResult r = g_real_create_view(d, info, a, out);
  if (r == VK_SUCCESS) {
    std::lock_guard<std::mutex> lock(g_guard_mutex);
    g_dead_objects.erase(H(*out));
    g_view_image[H(*out)] = H(info->image);
    g_dead_images.erase(H(info->image));  // (a live image's handle, made again)
  }
  return r;
}
void VKAPI_PTR DestroyImage(VkDevice d, VkImage image, const VkAllocationCallbacks* a) {
  if (image) CheckObjectInUse(0, H(image), "vkDestroyImage");
  if (image) {
    std::lock_guard<std::mutex> lock(g_guard_mutex);
    g_dead_images.insert(H(image));
  }
  g_real_destroy_image(d, image, a);
}
VkResult VKAPI_PTR CreateFramebuffer(VkDevice d, const VkFramebufferCreateInfo* info, const VkAllocationCallbacks* a,
                                     VkFramebuffer* out) {
  std::string stale;
  {
    std::lock_guard<std::mutex> lock(g_guard_mutex);
    for (uint32_t i = 0; i < info->attachmentCount && stale.empty(); ++i)
      if (std::string why = ViewDead(H(info->pAttachments[i])); !why.empty())
        stale = fmt::format("vkCreateFramebuffer with attachment {} view 0x{:X}: {}", i, H(info->pAttachments[i]), why);
  }
  if (!stale.empty()) ReportStale(stale);
  const VkResult r = g_real_create_framebuffer(d, info, a, out);
  if (r == VK_SUCCESS) {
    std::lock_guard<std::mutex> lock(g_guard_mutex);
    auto& views = g_framebuffer_views[H(*out)];
    views.clear();
    for (uint32_t i = 0; i < info->attachmentCount; ++i) views.push_back(H(info->pAttachments[i]));
  }
  return r;
}
void VKAPI_PTR DestroyFramebuffer(VkDevice d, VkFramebuffer fb, const VkAllocationCallbacks* a) {
  if (fb) {
    std::lock_guard<std::mutex> lock(g_guard_mutex);
    g_framebuffer_views.erase(H(fb));
  }
  g_real_destroy_framebuffer(d, fb, a);
}
void VKAPI_PTR BeginPass(VkCommandBuffer cb, const VkRenderPassBeginInfo* info, VkSubpassContents contents) {
  std::string stale;
  {
    std::lock_guard<std::mutex> lock(g_guard_mutex);
    if (auto it = g_framebuffer_views.find(H(info->framebuffer)); it != g_framebuffer_views.end())
      g_cmd_objects[H(cb)].insert(it->second.begin(), it->second.end());
    if (auto it = g_framebuffer_views.find(H(info->framebuffer)); it != g_framebuffer_views.end())
      for (size_t i = 0; i < it->second.size() && stale.empty(); ++i)
        if (std::string why = ViewDead(it->second[i]); !why.empty())
          stale = fmt::format("vkCmdBeginRenderPass, framebuffer 0x{:X} attachment {} view 0x{:X}: {}",
                              H(info->framebuffer), i, it->second[i], why);
  }
  if (!stale.empty()) ReportStale(stale);
  g_next_begin_pass(cb, info, contents);
}
void RenderingUses(VkCommandBuffer cb, const VkRenderingInfo* info) {  // (the guard's mutex held)
  auto& used = g_cmd_objects[H(cb)];
  for (uint32_t i = 0; i < info->colorAttachmentCount; ++i)
    for (VkImageView v : {info->pColorAttachments[i].imageView, info->pColorAttachments[i].resolveImageView})
      if (v) used.insert(H(v));
  for (const VkRenderingAttachmentInfo* at : {info->pDepthAttachment, info->pStencilAttachment})
    if (at && at->imageView) used.insert(H(at->imageView));
}
std::string RenderingDead(const VkRenderingInfo* info) {  // (the guard's mutex held)
  for (uint32_t i = 0; i < info->colorAttachmentCount; ++i)
    for (VkImageView v : {info->pColorAttachments[i].imageView, info->pColorAttachments[i].resolveImageView})
      if (v)
        if (std::string why = ViewDead(H(v)); !why.empty())
          return fmt::format("vkCmdBeginRendering, colour attachment {} view 0x{:X}: {}", i, H(v), why);
  for (const VkRenderingAttachmentInfo* at : {info->pDepthAttachment, info->pStencilAttachment})
    if (at && at->imageView)
      if (std::string why = ViewDead(H(at->imageView)); !why.empty())
        return fmt::format("vkCmdBeginRendering, depth or stencil view 0x{:X}: {}", H(at->imageView), why);
  return {};
}
void VKAPI_PTR BeginRendering(VkCommandBuffer cb, const VkRenderingInfo* info) {
  std::string stale;
  {
    std::lock_guard<std::mutex> lock(g_guard_mutex);
    stale = RenderingDead(info);
    RenderingUses(cb, info);
  }
  if (!stale.empty()) ReportStale(stale);
  g_next_begin_rendering(cb, info);
}
void VKAPI_PTR BeginRenderingKhr(VkCommandBuffer cb, const VkRenderingInfo* info) {
  std::string stale;
  {
    std::lock_guard<std::mutex> lock(g_guard_mutex);
    stale = RenderingDead(info);
    RenderingUses(cb, info);
  }
  if (!stale.empty()) ReportStale(stale);
  g_next_begin_rendering_khr(cb, info);
}
void VKAPI_PTR DestroyView(VkDevice d, VkImageView view, const VkAllocationCallbacks* a) {
  if (view) CheckObjectInUse(H(view), 0, "vkDestroyImageView");
  if (view) {
    std::lock_guard<std::mutex> lock(g_guard_mutex);
    g_dead_objects.insert(H(view));
  }
  g_real_destroy_view(d, view, a);
}
VkResult VKAPI_PTR CreateBuf(VkDevice d, const VkBufferCreateInfo* info, const VkAllocationCallbacks* a, VkBuffer* out) {
  const VkResult r = g_real_create_buffer(d, info, a, out);
  if (r == VK_SUCCESS) {
    std::lock_guard<std::mutex> lock(g_guard_mutex);
    g_dead_objects.erase(H(*out) | 1);
  }
  return r;
}
void VKAPI_PTR DestroyBuf(VkDevice d, VkBuffer buffer, const VkAllocationCallbacks* a) {
  if (buffer) CheckObjectInUse(H(buffer) | 1, 0, "vkDestroyBuffer");
  if (buffer) {
    std::lock_guard<std::mutex> lock(g_guard_mutex);
    g_dead_objects.insert(H(buffer) | 1);
  }
  g_real_destroy_buffer(d, buffer, a);
}
template <typename F>
int HookDevice(F& fn, F& real, F replacement) {
  if (!fn) return 0;
  real = fn;
  fn = replacement;
  return 1;
}

void InstallRaceCheck(Recorder* recorder, VkDevice device) {
  g_race_recorder = recorder;
  g_vk_device = device;
  const int commands =
      NXR_HOOK(vkCmdDraw) + NXR_HOOK(vkCmdDrawIndexed) + NXR_HOOK(vkCmdDrawIndirect) + NXR_HOOK(vkCmdDrawIndexedIndirect) +
      NXR_HOOK(vkCmdDispatch) + NXR_HOOK(vkCmdDispatchIndirect) + NXR_HOOK(vkCmdBindPipeline) +
      NXR_HOOK(vkCmdBindDescriptorSets) + NXR_HOOK(vkCmdBindVertexBuffers) + NXR_HOOK(vkCmdBindIndexBuffer) +
      NXR_HOOK(vkCmdPushConstants) + NXR_HOOK(vkCmdPipelineBarrier) + NXR_HOOK(vkCmdCopyBuffer) +
      NXR_HOOK(vkCmdCopyImage) + NXR_HOOK(vkCmdBlitImage) + NXR_HOOK(vkCmdCopyBufferToImage) +
      NXR_HOOK(vkCmdCopyImageToBuffer) + NXR_HOOK(vkCmdUpdateBuffer) + NXR_HOOK(vkCmdFillBuffer) +
      NXR_HOOK(vkCmdClearColorImage) + NXR_HOOK(vkCmdClearDepthStencilImage) + NXR_HOOK(vkCmdClearAttachments) +
      NXR_HOOK(vkCmdResolveImage) + NXR_HOOK(vkCmdBeginRenderPass) + NXR_HOOK(vkCmdEndRenderPass) +
      NXR_HOOK(vkCmdNextSubpass) + NXR_HOOK(vkCmdSetViewport) + NXR_HOOK(vkCmdSetScissor) +
      NXR_HOOK(vkCmdSetBlendConstants) + NXR_HOOK(vkCmdSetStencilReference) + NXR_HOOK(vkCmdBeginQuery) +
      NXR_HOOK(vkCmdEndQuery) + NXR_HOOK(vkCmdResetQueryPool) + NXR_HOOK(vkCmdWriteTimestamp) +
      NXR_HOOK(vkCmdCopyQueryPoolResults) + NXR_HOOK(vkCmdExecuteCommands) + NXR_HOOK(vkBeginCommandBuffer) +
      NXR_HOOK(vkEndCommandBuffer) + NXR_HOOK(vkResetCommandBuffer) + NXR_HOOK(vkCmdBeginRendering) +
      NXR_HOOK(vkCmdEndRendering) + NXR_HOOK(vkCmdBeginRenderingKHR) + NXR_HOOK(vkCmdEndRenderingKHR) +
      NXR_HOOK(vkCmdPipelineBarrier2) + NXR_HOOK(vkCmdPipelineBarrier2KHR) + NXR_HOOK(vkCmdBeginDebugUtilsLabelEXT) +
      NXR_HOOK(vkCmdEndDebugUtilsLabelEXT);
  const int queues = NXR_HOOK_QUEUE(vkQueueSubmit) + NXR_HOOK_QUEUE(vkQueueSubmit2) + NXR_HOOK_QUEUE(vkQueueSubmit2KHR) +
                     NXR_HOOK_QUEUE(vkQueueBindSparse) + NXR_HOOK_QUEUE(vkQueuePresentKHR) +
                     NXR_HOOK_QUEUE(vkQueueWaitIdle);
  const int others = HookDevice(vkAllocateCommandBuffers, g_real_alloc_cmd, &AllocCmd) +
                     HookDevice(vkFreeCommandBuffers, g_real_free_cmd, &FreeCmd) +
                     HookDevice(vkResetCommandPool, g_real_reset_cmd_pool, &ResetCmdPool) +
                     HookDevice(vkAllocateDescriptorSets, g_real_alloc_sets, &AllocSets) +
                     HookDevice(vkFreeDescriptorSets, g_real_free_sets, &FreeSets) +
                     HookDevice(vkResetDescriptorPool, g_real_reset_desc_pool, &ResetDescPool) +
                     HookDevice(vkUpdateDescriptorSets, g_real_update_sets, &UpdateSets);
  // The lifetime tracker's, over the guards' (each calls the next).
  int lifetimes = 0;
  if (vkCmdBindDescriptorSets) g_next_bind_sets = vkCmdBindDescriptorSets, vkCmdBindDescriptorSets = &BindSets, ++lifetimes;
  if (vkBeginCommandBuffer) g_next_begin = vkBeginCommandBuffer, vkBeginCommandBuffer = &BeginCb, ++lifetimes;
  if (vkResetCommandBuffer) g_next_reset_cb = vkResetCommandBuffer, vkResetCommandBuffer = &ResetCb, ++lifetimes;
  if (vkQueueSubmit) g_next_submit = vkQueueSubmit, vkQueueSubmit = &SubmitQueue, ++lifetimes;
  lifetimes += HookDevice(vkDestroyDescriptorPool, g_real_destroy_desc_pool, &DestroyDescPool);
  lifetimes += HookDevice(vkResetFences, g_real_reset_fences, &ResetFences);
  lifetimes += HookDevice(vkDestroyFence, g_real_destroy_fence, &DestroyFence);
  lifetimes += HookDevice(vkCreateImageView, g_real_create_view, &CreateView);
  lifetimes += HookDevice(vkDestroyImageView, g_real_destroy_view, &DestroyView);
  lifetimes += HookDevice(vkCreateBuffer, g_real_create_buffer, &CreateBuf);
  lifetimes += HookDevice(vkDestroyBuffer, g_real_destroy_buffer, &DestroyBuf);
  lifetimes += HookDevice(vkDestroyImage, g_real_destroy_image, &DestroyImage);
  lifetimes += HookDevice(vkCreateFramebuffer, g_real_create_framebuffer, &CreateFramebuffer);
  lifetimes += HookDevice(vkDestroyFramebuffer, g_real_destroy_framebuffer, &DestroyFramebuffer);
  // (Over the guards' command hooks: each calls the next.)
  if (vkCmdBeginRenderPass) g_next_begin_pass = vkCmdBeginRenderPass, vkCmdBeginRenderPass = &BeginPass, ++lifetimes;
  if (vkCmdBeginRendering) g_next_begin_rendering = vkCmdBeginRendering, vkCmdBeginRendering = &BeginRendering, ++lifetimes;
  if (vkCmdBeginRenderingKHR)
    g_next_begin_rendering_khr = vkCmdBeginRenderingKHR, vkCmdBeginRenderingKHR = &BeginRenderingKhr, ++lifetimes;
  REXLOG_INFO("[native_x_renderer] race check on (NXR_RACE_CHECK): {} command buffer calls, {} queue calls and {} pool "
              "and set calls checked; descriptor sets' lifetimes followed ({} calls; device {})",
              commands, queues, others, lifetimes, device ? "known" : "NOT KNOWN: lifetimes not followed");
}
}  // namespace

void Device::RaceSelfTest() {
  if (!g_race_recorder || !recorder_.threaded()) {
    REXLOG_WARN("[native_x_renderer] race check's self-test: no check or no recorder thread");
    return;
  }
  // A command on the recorder's thread, then it stays busy a while; meanwhile this thread records into the same
  // command buffer (the probe: checked, not passed on).
  std::atomic<VkCommandBuffer> cb{VK_NULL_HANDLE};
  recorder_.Do([&cb](IDeviceContext* context) {
    RefCntAutoPtr<IDeviceContextVk> vk(context, IID_DeviceContextVk);
    if (vk) {
      const VkCommandBuffer b = vk->GetVkCommandBuffer();
      g_recorder_cmd.store(b, std::memory_order_relaxed);
      cb.store(b, std::memory_order_release);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
  });
  recorder_.Publish();
  for (int i = 0; i < 100 && !cb.load(std::memory_order_acquire); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  const uint64_t before = g_race_count.load();
  if (const VkCommandBuffer b = cb.load(std::memory_order_acquire); b && vkCmdPipelineBarrier) {
    g_race_probe.store(true, std::memory_order_release);
    vkCmdPipelineBarrier(b, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0,
                         nullptr, 0, nullptr);
    g_race_probe.store(false, std::memory_order_release);
  }
  recorder_.Drain();
  REXLOG_INFO("[native_x_renderer] race check's self-test: {}",
              g_race_count.load() > before ? "the race made on purpose was caught" : "NOT CAUGHT: the check does not work");
  // The guard's: another thread holds a made-up queue a while; this one comes to it meanwhile.
  const uint64_t key = GuardKey(kGuardQueue, reinterpret_cast<void*>(uintptr_t(0x5E1F7E57)));
  std::atomic<bool> holding{false};
  std::thread other([&] {
    const bool held = GuardEnter(key, kGuardQueue, "the self-test's hold");
    holding.store(true, std::memory_order_release);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    GuardExit(key, held);
  });
  while (!holding.load(std::memory_order_acquire)) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  const uint64_t guard_before = g_guard_races.load();
  GuardExit(key, GuardEnter(key, kGuardQueue, "the self-test's own call (made on purpose)"));
  other.join();
  REXLOG_INFO("[native_x_renderer] race check's self-test (two threads on one queue): {}",
              g_guard_races.load() > guard_before ? "caught" : "NOT CAUGHT: the guard does not work");
  // The lifetime tracker's: a made-up set of a made-up pool in a submission whose fence (a real one, never signalled)
  // is not done; the pool reset meanwhile.
  if (g_vk_device && vkCreateFence && vkDestroyFence) {
    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence = VK_NULL_HANDLE;
    if (vkCreateFence(g_vk_device, &fci, nullptr, &fence) == VK_SUCCESS) {
      const uint64_t fake_pool = 0x5E1F7E570000ull, fake_set = 0x5E1F7E571000ull;
      {
        std::lock_guard<std::mutex> lock(g_guard_mutex);
        g_set_pool[fake_set] = fake_pool;
        Flight f;
        f.fence = fence, f.pools = {fake_pool}, f.sets = {reinterpret_cast<VkDescriptorSet>(uintptr_t(fake_set))};
        g_flights.push_back(std::move(f));
      }
      const uint64_t lifetime_before = g_lifetime_races.load();
      CheckSetsInUse(fake_pool, nullptr, 0, "the self-test's reset (made on purpose)");
      {
        std::lock_guard<std::mutex> lock(g_guard_mutex);
        std::erase_if(g_flights, [fence](const Flight& f) { return f.fence == fence; });
        g_set_pool.erase(fake_set);
      }
      vkDestroyFence(g_vk_device, fence, nullptr);
      REXLOG_INFO("[native_x_renderer] race check's self-test (a pool reset while in use): {}",
                  g_lifetime_races.load() > lifetime_before ? "caught" : "NOT CAUGHT: the tracker does not work");
      // The dead objects': a made-up set written with a made-up view, the view destroyed (marked so), the set
      // checked as a bind would check it.
      const uint64_t stale_before = g_stale_races.load();
      {
        std::lock_guard<std::mutex> lock(g_guard_mutex);
        g_set_objects[fake_set] = {{0u, 0x5E1F7E572000ull}};
        g_dead_objects.insert(0x5E1F7E572000ull);
      }
      std::string text;
      {
        std::lock_guard<std::mutex> lock(g_guard_mutex);
        for (const auto& [slot, o] : g_set_objects[fake_set])
          if (g_dead_objects.count(o)) text = "the self-test's set bound, its view destroyed (made on purpose)";
        g_set_objects.erase(fake_set);
        g_dead_objects.erase(0x5E1F7E572000ull);
      }
      if (!text.empty()) ReportStale(text);
      REXLOG_INFO("[native_x_renderer] race check's self-test (a set holding a destroyed view): {}",
                  g_stale_races.load() > stale_before ? "caught" : "NOT CAUGHT: the dead objects' check does not work");
      VkFence fence2 = VK_NULL_HANDLE;
      if (vkCreateFence(g_vk_device, &fci, nullptr, &fence2) == VK_SUCCESS) {
        const uint64_t fake_view = 0x5E1F7E573000ull;
        {
          std::lock_guard<std::mutex> lock(g_guard_mutex);
          Flight f;
          f.fence = fence2, f.objects = {fake_view};
          g_flights.push_back(std::move(f));
        }
        const uint64_t inflight_before = g_inflight_destroys.load();
        CheckObjectInUse(fake_view, 0, "the self-test's vkDestroyImageView (made on purpose)");
        {
          std::lock_guard<std::mutex> lock(g_guard_mutex);
          std::erase_if(g_flights, [fence2](const Flight& f) { return f.fence == fence2; });
        }
        vkDestroyFence(g_vk_device, fence2, nullptr);
        REXLOG_INFO("[native_x_renderer] race check's self-test (a view destroyed while in flight): {}",
                    g_inflight_destroys.load() > inflight_before ? "caught" : "NOT CAUGHT: the in-flight check does not work");
      }
    }
  }
}

// D229: the memory binds the driver reports (NXR_DEVICE_FAULT), kept for naming a fault's address.
namespace {
struct BindRecord {
  uint64_t base = 0, size = 0;
  bool bound = true;
  uint64_t handle = 0;
  int type = 0;
  std::string name;
  uint64_t order = 0;
};
std::mutex g_binds_mutex;
std::vector<BindRecord> g_binds;
uint64_t g_bind_order = 0;
VkBool32 VKAPI_PTR OnBindingReport(VkDebugUtilsMessageSeverityFlagBitsEXT, VkDebugUtilsMessageTypeFlagsEXT type,
                                   const VkDebugUtilsMessengerCallbackDataEXT* data, void*) {
  if (!(type & VK_DEBUG_UTILS_MESSAGE_TYPE_DEVICE_ADDRESS_BINDING_BIT_EXT) || !data) return VK_FALSE;
  for (auto* next = static_cast<const VkBaseInStructure*>(data->pNext); next; next = next->pNext) {
    if (next->sType != VK_STRUCTURE_TYPE_DEVICE_ADDRESS_BINDING_CALLBACK_DATA_EXT) continue;
    const auto* b = reinterpret_cast<const VkDeviceAddressBindingCallbackDataEXT*>(next);
    BindRecord r;
    r.base = b->baseAddress, r.size = b->size, r.bound = b->bindingType == VK_DEVICE_ADDRESS_BINDING_TYPE_BIND_EXT;
    if (data->objectCount > 0 && data->pObjects) {
      r.handle = data->pObjects[0].objectHandle, r.type = int(data->pObjects[0].objectType);
      if (data->pObjects[0].pObjectName) r.name = data->pObjects[0].pObjectName;
    }
    std::lock_guard<std::mutex> lock(g_binds_mutex);
    r.order = ++g_bind_order;
    if (g_binds.size() < 400000) g_binds.push_back(std::move(r));
  }
  return VK_FALSE;
}
}  // namespace

void Device::StartBindingReport() {
  RefCntAutoPtr<IRenderDeviceVk> device_vk(device_, IID_RenderDeviceVk);
  if (!device_vk || !vkGetInstanceProcAddr) return;
  const VkInstance instance = device_vk->GetVkInstance();
  // DiligentCore's own messenger (errors) also loads the names' function, so the objects made from now on are named.
  VulkanUtilities::SetupDebugUtils(instance, VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
                                   VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT, 0, nullptr, nullptr);
  const auto create = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
      vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT"));
  if (!create) {
    REXLOG_ERROR("[native_x_renderer] device fault: no debug utils messenger");
    return;
  }
  VkDebugUtilsMessengerCreateInfoEXT ci{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
  ci.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_VERBOSE_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT |
                       VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
  ci.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_DEVICE_ADDRESS_BINDING_BIT_EXT;
  ci.pfnUserCallback = OnBindingReport;
  VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
  const VkResult r = create(instance, &ci, nullptr, &messenger);
  REXLOG_INFO("[native_x_renderer] device fault: the address binding report {} (result {})",
              r == VK_SUCCESS ? "listened to" : "not available", int(r));
}

// D229: the breadcrumbs' memory (NXR_DEVICE_FAULT): 64 slots of two counts, host visible and coherent, mapped.
namespace {
VkBuffer g_marker_buffer = VK_NULL_HANDLE;
VkDeviceMemory g_marker_memory = VK_NULL_HANDLE;
volatile uint32_t* g_marker_data = nullptr;
std::atomic<uint32_t> g_marker_count{0};
const char* g_marker_names[64] = {};
}  // namespace

uint32_t MaxStorageBufferRange(IRenderDevice* device) {
  RefCntAutoPtr<IRenderDeviceVk> device_vk(device, IID_RenderDeviceVk);
  if (!device_vk) return UINT32_MAX;
  VkPhysicalDeviceProperties properties{};
  vkGetPhysicalDeviceProperties(device_vk->GetVkPhysicalDevice(), &properties);
  return properties.limits.maxStorageBufferRange;
}

// Rendering plan stage 1b/4: the verdict on a saved Vulkan pipeline cache for this device (its header).
const char* PipelineCacheVerdict(IRenderDevice* device, const std::vector<uint8_t>& blob) {
  RefCntAutoPtr<IRenderDeviceVk> device_vk(device, IID_RenderDeviceVk);
  if (!device_vk) return "this card and driver";
  if (blob.size() < 32) return "damaged (shorter than its header): not used";
  uint32_t header[4];
  std::memcpy(header, blob.data(), sizeof(header));
  VkPhysicalDeviceProperties p{};
  vkGetPhysicalDeviceProperties(device_vk->GetVkPhysicalDevice(), &p);
  if (header[0] < 32 || header[1] != VK_PIPELINE_CACHE_HEADER_VERSION_ONE) return "damaged (an unknown header): not used";
  if (header[2] != p.vendorID || header[3] != p.deviceID) return "another card's: not used";
  if (std::memcmp(blob.data() + 16, p.pipelineCacheUUID, VK_UUID_SIZE) != 0) return "another driver's (the driver changed): not used";
  return "this card and driver";
}

std::string DriverKey(IRenderDevice* device) {
  RefCntAutoPtr<IRenderDeviceVk> device_vk(device, IID_RenderDeviceVk);
  if (!device_vk) return "no Vulkan device";
  VkPhysicalDeviceProperties p{};
  vkGetPhysicalDeviceProperties(device_vk->GetVkPhysicalDevice(), &p);
  std::string key = fmt::format("driver {:04X}:{:04X} {:08X} ", p.vendorID, p.deviceID, p.driverVersion);
  for (uint8_t b : p.pipelineCacheUUID) key += fmt::format("{:02X}", b);
  return key;
}

// The device's shaderClipDistance (DiligentCore enables it where supported: diligent_patches/0013).
bool ClipDistanceSupported(IRenderDevice* device) {
  RefCntAutoPtr<IRenderDeviceVk> device_vk(device, IID_RenderDeviceVk);
  if (!device_vk) return false;
  VkPhysicalDeviceFeatures features{};
  vkGetPhysicalDeviceFeatures(device_vk->GetVkPhysicalDevice(), &features);
  return features.shaderClipDistance == VK_TRUE;
}

bool FloatPreserveSupported(IRenderDevice* device) {
  RefCntAutoPtr<IRenderDeviceVk> device_vk(device, IID_RenderDeviceVk);
  if (!device_vk || !vkGetPhysicalDeviceProperties2) return false;
  VkPhysicalDeviceFloatControlsProperties floats{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FLOAT_CONTROLS_PROPERTIES};
  VkPhysicalDeviceProperties2 props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
  props.pNext = &floats;
  vkGetPhysicalDeviceProperties2(device_vk->GetVkPhysicalDevice(), &props);
  return props.properties.apiVersion >= VK_API_VERSION_1_2 && floats.shaderSignedZeroInfNanPreserveFloat32 == VK_TRUE;
}

void Device::StartMarkers() {
  RefCntAutoPtr<IRenderDeviceVk> device_vk(device_, IID_RenderDeviceVk);
  if (!device_vk || !vkCmdWriteBufferMarkerAMD) {
    REXLOG_WARN("[native_x_renderer] device fault: no buffer markers (VK_AMD_buffer_marker)");
    return;
  }
  const VkDevice d = device_vk->GetVkDevice();
  VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  bci.size = 64 * 2 * sizeof(uint32_t);
  bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  if (vkCreateBuffer(d, &bci, nullptr, &g_marker_buffer) != VK_SUCCESS) return;
  VkMemoryRequirements req{};
  vkGetBufferMemoryRequirements(d, g_marker_buffer, &req);
  VkPhysicalDeviceMemoryProperties props{};
  vkGetPhysicalDeviceMemoryProperties(device_vk->GetVkPhysicalDevice(), &props);
  uint32_t type = UINT32_MAX;
  const VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
  for (uint32_t i = 0; i < props.memoryTypeCount && type == UINT32_MAX; ++i)
    if ((req.memoryTypeBits & (1u << i)) && (props.memoryTypes[i].propertyFlags & want) == want) type = i;
  if (type == UINT32_MAX) return;
  VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  mai.allocationSize = req.size;
  mai.memoryTypeIndex = type;
  if (vkAllocateMemory(d, &mai, nullptr, &g_marker_memory) != VK_SUCCESS) return;
  vkBindBufferMemory(d, g_marker_buffer, g_marker_memory, 0);
  void* mapped = nullptr;
  if (vkMapMemory(d, g_marker_memory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) return;
  std::memset(mapped, 0, size_t(bci.size));
  g_marker_data = static_cast<volatile uint32_t*>(mapped);
  REXLOG_INFO("[native_x_renderer] device fault: breadcrumbs on (VK_AMD_buffer_marker, 64 passes)");
}

void Device::FaultMarker(IDeviceContext* context, int slot, bool begin, const char* name) {
  if (!g_marker_data || !context || slot < 0 || slot >= 64) return;
  RefCntAutoPtr<IDeviceContextVk> vk(context, IID_DeviceContextVk);
  if (!vk) return;
  const VkCommandBuffer cb = vk->GetVkCommandBuffer();
  if (!cb) return;
  g_marker_names[slot] = name;
  const uint32_t value = ++g_marker_count;
  vkCmdWriteBufferMarkerAMD(cb, begin ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                            g_marker_buffer, VkDeviceSize(slot * 2 + (begin ? 0 : 1)) * sizeof(uint32_t), value);
}

// D229: the driver's report of why the device was lost (NXR_DEVICE_FAULT), once.
void Device::ReportFault() {
  if (!fault_report_ || fault_reported_ || !device_) return;
  fault_reported_ = true;
  RefCntAutoPtr<IRenderDeviceVk> device_vk(device_, IID_RenderDeviceVk);
  if (!device_vk || !vkGetDeviceProcAddr) return;
  const VkDevice vk = device_vk->GetVkDevice();
  const auto get = reinterpret_cast<PFN_vkGetDeviceFaultInfoEXT>(vkGetDeviceProcAddr(vk, "vkGetDeviceFaultInfoEXT"));
  if (!get) {
    REXLOG_ERROR("[native_x_renderer] device fault: vkGetDeviceFaultInfoEXT not there");
    return;
  }
  if (g_marker_data) {
    // Each pass's last start and end the GPU wrote; a start after its end: the GPU was in it.
    std::string in, last;
    uint32_t newest = 0;
    int newest_slot = -1;
    for (int s = 0; s < 64; ++s) {
      const uint32_t b = g_marker_data[s * 2], e = g_marker_data[s * 2 + 1];
      if (!b && !e) continue;
      if (b > e) in += fmt::format("{}\"{}\" (started #{}, last ended #{})", in.empty() ? "" : "; ",
                                   g_marker_names[s] ? g_marker_names[s] : "?", b, e);
      if (std::max(b, e) > newest) newest = std::max(b, e), newest_slot = s;
    }
    if (newest_slot >= 0)
      last = fmt::format("\"{}\" #{} (written {} of {})", g_marker_names[newest_slot] ? g_marker_names[newest_slot] : "?",
                         newest, g_marker_data[newest_slot * 2] == newest ? "start" : "end", g_marker_count.load());
    REXLOG_ERROR("[native_x_renderer] device fault: breadcrumbs: in progress on the GPU: {}; the newest written: {}",
                 in.empty() ? "none" : in, last.empty() ? "none" : last);
  }
  VkDeviceFaultCountsEXT counts{VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT};
  VkResult result = get(vk, &counts, nullptr);
  std::vector<VkDeviceFaultAddressInfoEXT> addresses(counts.addressInfoCount);
  std::vector<VkDeviceFaultVendorInfoEXT> vendors(counts.vendorInfoCount);
  counts.vendorBinarySize = 0;
  VkDeviceFaultInfoEXT info{VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_EXT};
  info.pAddressInfos = addresses.empty() ? nullptr : addresses.data();
  info.pVendorInfos = vendors.empty() ? nullptr : vendors.data();
  result = get(vk, &counts, &info);
  REXLOG_ERROR("[native_x_renderer] device fault (result {}): \"{}\"; {} addresses, {} vendor reports; races seen "
               "(NXR_RACE_CHECK): {} by the recorder's rule, {} by the guards, {} descriptor lifetimes (of {} checks; {} "
               "fences reset), {} dead objects bound or written ({} destroyed while in flight)",
               int(result), info.description, counts.addressInfoCount, counts.vendorInfoCount, g_race_count.load(),
               g_guard_races.load(), g_lifetime_races.load(), g_lifetime_checks.load(), g_fences_reset.load(),
               g_stale_races.load(), g_inflight_destroys.load());
  {
    std::lock_guard<std::mutex> lock(g_guard_mutex);
    if (!g_thread_counts.empty())
      REXLOG_ERROR("[native_x_renderer] device fault: the threads in Vulkan calls: {}", InventoryLine());
  }
  for (uint32_t i = 0; i < counts.addressInfoCount && i < addresses.size(); ++i) {
    const uint64_t at = addresses[i].reportedAddress, precision = std::max<uint64_t>(addresses[i].addressPrecision, 1);
    REXLOG_ERROR("[native_x_renderer] device fault: address {} type {} at 0x{:016X} (precision {})", i,
                 int(addresses[i].addressType), at, precision);
    // What was ever bound over that page (the latest first), and the nearest below it.
    const uint64_t lo = at & ~(precision - 1), hi = lo + precision;
    std::lock_guard<std::mutex> lock(g_binds_mutex);
    REXLOG_ERROR("[native_x_renderer] device fault: {} memory binds reported in all", g_binds.size());
    int shown = 0;
    for (auto it = g_binds.rbegin(); it != g_binds.rend() && shown < 12; ++it) {
      if (it->base < hi && it->base + it->size > lo) {
        ++shown;
        REXLOG_ERROR("[native_x_renderer] device fault:   #{} {} 0x{:016X}..0x{:016X} ({} bytes) object type {} 0x{:X} \"{}\"",
                     it->order, it->bound ? "bound" : "UNBOUND", it->base, it->base + it->size, it->size, it->type,
                     it->handle, it->name);
      }
    }
    const BindRecord* below = nullptr;
    for (const auto& b : g_binds)
      if (b.bound && b.base + b.size <= lo && (!below || b.base + b.size > below->base + below->size)) below = &b;
    if (below)
      REXLOG_ERROR("[native_x_renderer] device fault:   nearest below: #{} 0x{:016X}..0x{:016X} \"{}\" ({} bytes short)",
                   below->order, below->base, below->base + below->size, below->name, lo - (below->base + below->size));
    if (!shown) REXLOG_ERROR("[native_x_renderer] device fault:   nothing reported bound over that page");
  }
  for (uint32_t i = 0; i < counts.vendorInfoCount && i < vendors.size(); ++i)
    REXLOG_ERROR("[native_x_renderer] device fault: vendor {} \"{}\" code 0x{:X} data 0x{:X}", i, vendors[i].description,
                 uint64_t(vendors[i].vendorFaultCode), uint64_t(vendors[i].vendorFaultData));
}

bool Device::RemakeSwapChain() {
  // The frame's work submitted (its frame fence signal too, or WaitForFramesInFlight would wait for it forever) and the
  // GPU idle before the swap chain's images go.
  try {
    context_->Flush();
    device_->IdleGPU();
  } catch (const std::exception& e) {
    REXLOG_ERROR("[native_x_renderer] waiting for the GPU before the new swap chain: {}", e.what());
  }
  swap_chain_.Release();
  g_swap_chain_failed.store(false);
  for (int attempt = 0; attempt < 3; ++attempt) {
    if (attempt) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    if (CreateSwapChain()) {
      g_swap_chain_failed.store(false);  // a failed attempt before this one reported itself
      return true;
    }
  }
  return false;
}

ITextureView* Device::BackBuffer() {
  if (g_swap_chain_failed.load() && !RebuildSwapChain("drawing", "it had failed before"))
    throw std::runtime_error("no swap chain on the game window");
  try {
    return swap_chain_->GetCurrentBackBufferRTV();
  } catch (const std::exception& e) {
    if (!RebuildSwapChain("acquiring an image", e.what())) throw;
  }
  return swap_chain_->GetCurrentBackBufferRTV();
}

bool Device::UpdateSize() {
#ifdef _WIN32
  RECT rect{};
  if (!GetClientRect(static_cast<HWND>(window_), &rect)) return false;
  uint32_t width = uint32_t(rect.right - rect.left), height = uint32_t(rect.bottom - rect.top);
#else
  // The window's size in pixels as the SDK tracks it (the surface has no size of its own on Wayland).
  const auto* host = static_cast<const HostWindow*>(window_);
  uint32_t width = swap_chain_->GetDesc().Width, height = swap_chain_->GetDesc().Height;
  if (host && host->pixel_size && host->pixel_size(false) && host->pixel_size(true)) {
    width = host->pixel_size(false), height = host->pixel_size(true);
  }
#endif
  if (!width || !height) return false;
  const auto& desc = swap_chain_->GetDesc();
  if (desc.Width == width && desc.Height == height) return true;
#ifndef _WIN32
  // D159: an X11 surface (XWayland too) has a size of its own, and DiligentCore makes the swap chain at that size
  // whatever it is asked. The SDK's size can be out of date: under XWayland on a scaled desktop, an SDL size event
  // lost in the exclusive Fullscreen's emulated mode switch left the SDK at the desktop's maximised 1038x506 while the
  // window was 1920x1080 (the ROG Ally at 185%, 3 game starts of 9 on 11 Nov 2026). Asking for it again every frame
  // rebuilt the swap chain 90 times a second, and the menus were laid out for the wrong size. A size the surface did
  // not take is not asked for again, and the SDK is told the surface's (an SDL size event of its own), so both agree
  // from then on.
  if (width == refused_width_ && height == refused_height_) return true;
  swap_chain_->Resize(width, height);
  if (g_swap_chain_failed.load()) {
    RebuildSwapChain("resizing", "see DiligentCore's line above");
    return true;
  }
  const auto& now = swap_chain_->GetDesc();
  diag::NoteSwapChainResize(now.Width, now.Height);
  if (now.Width != width || now.Height != height) {
    refused_width_ = width, refused_height_ = height;
    if (real_size_notes_ < 5) {
      ++real_size_notes_;
      REXLOG_WARN("[native_x_renderer] the window's size as the SDK has it, {}x{}, is not its surface's, {}x{}: the "
                  "surface's size is kept and given to the SDK (D159)",
                  width, height, now.Width, now.Height);
    }
    const auto* host = static_cast<const HostWindow*>(window_);
    if (host && host->real_pixel_size) host->real_pixel_size(now.Width, now.Height);
  } else {
    refused_width_ = refused_height_ = 0;
  }
#else
  swap_chain_->Resize(width, height);
  diag::NoteSwapChainResize(width, height);
  if (g_swap_chain_failed.load()) RebuildSwapChain("resizing", "see DiligentCore's line above");
#endif
  return true;
}

// The video memory (native_x_renderer.h QueryVideoMemory). VK_EXT_memory_budget's numbers are physical device level:
// a GPU that has the extension reports them without the device enabling it (Vulkan 1.1).
bool Device::QueryVideoMemory(VideoMemory* out) {
  RefCntAutoPtr<IRenderDeviceVk> device_vk(device_, IID_RenderDeviceVk);
  if (!device_vk || !vkGetPhysicalDeviceMemoryProperties2) return false;
  const VkPhysicalDevice physical = device_vk->GetVkPhysicalDevice();
  static const bool budget_ext = [physical] {
    uint32_t count = 0;
    if (!vkEnumerateDeviceExtensionProperties || vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, nullptr) != VK_SUCCESS)
      return false;
    std::vector<VkExtensionProperties> exts(count);
    if (vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, exts.data()) != VK_SUCCESS) return false;
    for (const auto& e : exts)
      if (!std::strcmp(e.extensionName, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME)) return true;
    return false;
  }();
  VkPhysicalDeviceMemoryBudgetPropertiesEXT budget{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT};
  VkPhysicalDeviceMemoryProperties2 props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2};
  if (budget_ext) props.pNext = &budget;
  vkGetPhysicalDeviceMemoryProperties2(physical, &props);
  *out = {};
  const auto& m = props.memoryProperties;
  for (uint32_t i = 0; i < m.memoryHeapCount; ++i) {
    if (!(m.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)) continue;
    out->heap_size += m.memoryHeaps[i].size;
    if (budget_ext) out->used += budget.heapUsage[i], out->budget += budget.heapBudget[i];
  }
  return out->heap_size > 0;
}

Device::FenceState Device::GetFenceState() {
  FenceState state{frame_, frame_fence_->GetCompletedValue(), 0, 0};
  if (ICommandQueue* queue = context_->LockCommandQueue()) {
    state.queue_next = queue->GetNextFenceValue();
    state.queue_completed = queue->GetCompletedFenceValue();
    context_->UnlockCommandQueue();
  }
  return state;
}

// The present modes for native_x_renderer_present_mode's value, in order; none: DiligentCore's for Present's sync
// interval (without V-Sync: MAILBOX, else IMMEDIATE, else FIFO).
// D107: V-Sync is FIFO, which every driver offers. NVIDIA's MAILBOX queued three frames whenever the game ran at the
// display's rate (16-19 ms from present to display at 160 Hz, FIFO 5.8 ms).
static std::vector<VkPresentModeKHR> PresentModesFor(const std::string& mode, bool vsync_mailbox) {
  if (mode == "vsync" && vsync_mailbox) return {VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_FIFO_KHR};
  if (mode == "vsync") return {VK_PRESENT_MODE_FIFO_KHR};
  if (mode == "mailbox") return {VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_FIFO_KHR};
  if (mode == "immediate") return {VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_FIFO_KHR};
  if (!mode.empty())
    REXLOG_WARN("[native_x_renderer] native_x_renderer_present_mode \"{}\" is not one: the default", mode);
  return {};
}

static const char* PresentModeText(const std::string& mode, bool vsync_mailbox) {
  return mode == "vsync" && vsync_mailbox ? "vsync on Linux (MAILBOX at the frame limit, else FIFO)"
         : mode == "vsync"     ? "vsync (FIFO)"
         : mode == "mailbox"   ? "mailbox (MAILBOX, else FIFO)"
         : mode == "immediate" ? "immediate (IMMEDIATE, else MAILBOX)"
                               : "default (MAILBOX, else IMMEDIATE)";
}

static std::atomic<int> g_vsync{-1};
void SetVsync(bool on) { g_vsync.store(on ? 1 : 0); }

std::string Device::WantedPresentMode() const {
  const int vsync = g_vsync.load();
  if (force_vsync_ || vsync == 1) return "vsync";
  return vsync == 0 ? "immediate" : REXCVAR_GET(native_x_renderer_present_mode);
}

void Device::ApplyPresentMode() {
  const std::string mode = WantedPresentMode();
  if (present_mode_applied_ && mode == present_mode_) return;
  REXLOG_INFO("[native_x_renderer] present mode changed to {}: a new swap chain", PresentModeText(mode, VsyncMailbox()));
  present_mode_applied_ = true;
  present_mode_ = mode;
  vsync_fallback_ = false;
  if (!RemakeSwapChain() && !RebuildSwapChain("changing the present mode", nullptr))
    throw std::runtime_error("no swap chain");
}

double Device::Present(double* submit_ms) {
  present_start_ = std::chrono::steady_clock::now();  // NXR_PRESENT_PARTS (below)
  context_->EnqueueSignal(frame_fence_, ++frame_);
  static const bool split = [] {
    const char* v = std::getenv("NXR_PRESENT_SPLIT");
    return v && *v == '1';
  }();
  if (split) {
    const auto start = std::chrono::steady_clock::now();
    context_->Flush();
    if (submit_ms)
      *submit_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  }
  if (g_swap_chain_failed.load()) {
    // The swap chain failed since the last present (a resize DiligentCore kept to itself): this frame is not shown.
    if (!RebuildSwapChain("presenting", "it had failed before")) throw std::runtime_error("no swap chain");
    return WaitForFramesInFlight();
  }
  try {
    DumpFrame();
#if defined(__APPLE__)
    TakeShot();
#endif
    // V-Sync off: the game paces itself (above). After a swap chain failure, on (issue 26, RebuildSwapChain).
    swap_chain_->Present(vsync_fallback_ ? 1 : 0);
  } catch (const std::exception& e) {
    // The frame is lost; the next one goes to the new swap chain.
    if (!RebuildSwapChain("presenting", e.what())) throw;
  }
  ApplyPresentMode();
  // NXR_PRESENT_PARTS=<file> (opt-linux, 14 Dec 2026, tests only): each present on the renderer's thread, in
  // microseconds, one a line: "since the last present, the present call, the wait for frames in flight".
  static FILE* const parts_file = [] {
    const char* path = std::getenv("NXR_PRESENT_PARTS");
    return path && *path ? std::fopen(path, "a") : nullptr;
  }();
  if (!parts_file) return WaitForFramesInFlight();
  static std::chrono::steady_clock::time_point last{};
  static uint32_t lines = 0;
  const auto t1 = std::chrono::steady_clock::now();
  const double waited = WaitForFramesInFlight();
  const auto t2 = std::chrono::steady_clock::now();
  const auto us = [](auto d) { return (long long)std::chrono::duration_cast<std::chrono::microseconds>(d).count(); };
  if (last.time_since_epoch().count())
    std::fprintf(parts_file, "%lld %lld %lld\n", us(present_start_ - last), us(t1 - present_start_), us(t2 - t1));
  if (++lines % 600 == 0) std::fflush(parts_file);
  last = present_start_;
  return waited;
}

// NXR_FRAME_DUMP=<dir>,<seconds>,<frames>[,<step>[,<every>]]: from that many seconds after the first present, that many presented
// frames in a row written to <dir>\<n>.bgra (n from 0): two 32-bit words, the width and height, then BGRA rows of
// every <step>th pixel of every <step>th row (2 by default). For checks frame by frame (a one frame flash); each frame
// waits for the GPU to finish, so the frame rate falls while it runs. <seconds> "rain": from when the rain's trace
// (sky.cpp TraceRain, NXR_RAIN_TRACE) sees the streaks as before 0.4.8.6 going up for 1.5 s (g_frame_dump_now).
// <every> (default 1): one presented frame in that many, for watching a long run (the horizon's black band, 0.4.8.6).
std::atomic<bool> g_frame_dump_now{false};
namespace {
// The frames the dump has written (DumpFrame); DumpStage stops copying once the burst is done.
int g_frames_dumped = 0;
}  // namespace
namespace {
struct FrameDumpConfig {
  std::string dir;
  double seconds = -1;
  int frames = 0, step = 2, every = 1;
  bool on_rain = false;
  bool stages = false;  // NXR_STAGE_DUMP=1
};
const FrameDumpConfig& DumpConfig() {
  static const FrameDumpConfig config = [] {
    FrameDumpConfig c;
    const char* v = std::getenv("NXR_FRAME_DUMP");
    if (!v || !*v) return c;
    std::string text = v;
    std::vector<std::string> parts;
    for (size_t at = 0;;) {
      const size_t comma = text.find(',', at);
      parts.push_back(text.substr(at, comma == std::string::npos ? std::string::npos : comma - at));
      if (comma == std::string::npos) break;
      at = comma + 1;
    }
    if (parts.size() < 3) return c;
    c.dir = parts[0];
    // The folder is made here: fopen does not make one, and a dump into a missing folder wrote nothing while its log
    // line still said "N frames in <dir>" (16 Dec 2026, upscalers-04812).
    std::error_code made;
    std::filesystem::create_directories(c.dir, made);
    c.on_rain = parts[1] == "rain";
    c.seconds = c.on_rain ? 0.0 : std::atof(parts[1].c_str());
    c.frames = std::atoi(parts[2].c_str());
    if (parts.size() > 3) c.step = std::max(1, std::atoi(parts[3].c_str()));
    if (parts.size() > 4) c.every = std::max(1, std::atoi(parts[4].c_str()));
    const char* s = std::getenv("NXR_STAGE_DUMP");
    // With a triggered burst too (16 Dec 2026: BF_DEV_CAMERA_WATCH's moving soldiers, for their motion vectors).
    c.stages = s && *s == '1';
    return c;
  }();
  return config;
}
std::chrono::steady_clock::time_point DumpStart() {
  static const auto start = std::chrono::steady_clock::now();
  return start;
}
float HalfToFloat(uint16_t h) {
  const uint32_t sign = uint32_t(h >> 15) << 31, exp = (h >> 10) & 31, man = h & 1023;
  if (exp == 0) {
    const float f = float(man) / 1024.0f / 16384.0f;
    return sign ? -f : f;
  }
  uint32_t bits = exp == 31 ? (sign | 0x7F800000u | (man << 13)) : (sign | ((exp + 112) << 23) | (man << 13));
  float f;
  std::memcpy(&f, &bits, 4);
  return f;
}
float SmallFloat(uint32_t v, uint32_t man_bits) {  // R11G11B10F's 11 or 10 bit floats (no sign)
  const uint32_t exp = v >> man_bits, man = v & ((1u << man_bits) - 1);
  if (exp == 0) return float(man) / float(1u << man_bits) / 16384.0f;
  if (exp == 31) return man ? std::numeric_limits<float>::quiet_NaN() : std::numeric_limits<float>::infinity();
  return std::ldexp(1.0f + float(man) / float(1u << man_bits), int(exp) - 15);
}
// A texel of a dump as BGRA 8 bits: a float format clamped to 0..1 (no tone map), and the stage dump's markers: NaN
// magenta, infinity cyan, a negative colour yellow.
void TexelToBgra(Diligent::TEXTURE_FORMAT format, const uint8_t* px, uint8_t* out) {
  using namespace Diligent;
  float c[4] = {0, 0, 0, 1};
  switch (format) {
    case TEX_FORMAT_RGBA8_UNORM:
    case TEX_FORMAT_RGBA8_UNORM_SRGB:
      out[0] = px[2], out[1] = px[1], out[2] = px[0], out[3] = px[3];
      return;
    case TEX_FORMAT_BGRA8_UNORM:
    case TEX_FORMAT_BGRA8_UNORM_SRGB:
      out[0] = px[0], out[1] = px[1], out[2] = px[2], out[3] = px[3];
      return;
    case TEX_FORMAT_R32_FLOAT:  // a depth copy: the float's own bits (not a picture; tools read the values)
      std::memcpy(out, px, 4);
      return;
    case TEX_FORMAT_R8_UNORM:  // a mask (D825's reactive mask), as grey
      out[0] = out[1] = out[2] = px[0], out[3] = 255;
      return;
    case TEX_FORMAT_RG16_FLOAT:  // motion vectors (D824): the two halves' own bits, as the depth copy's (a plane's
      std::memcpy(out, px, 4);   // vectors pass any picture's range); tools\bgra_png.py draws them from <n>_motion
      return;
    case TEX_FORMAT_RGBA16_FLOAT: {
      uint16_t h[4];
      std::memcpy(h, px, 8);
      for (int i = 0; i < 4; ++i) c[i] = HalfToFloat(h[i]);
      break;
    }
    case TEX_FORMAT_RGBA32_FLOAT:
      std::memcpy(c, px, 16);
      break;
    case TEX_FORMAT_R11G11B10_FLOAT: {
      uint32_t v;
      std::memcpy(&v, px, 4);
      c[0] = SmallFloat(v & 0x7FF, 6), c[1] = SmallFloat((v >> 11) & 0x7FF, 6), c[2] = SmallFloat(v >> 22, 5);
      break;
    }
    case TEX_FORMAT_RGB10A2_UNORM: {
      uint32_t v;
      std::memcpy(&v, px, 4);
      c[0] = float(v & 1023) / 1023.0f, c[1] = float((v >> 10) & 1023) / 1023.0f, c[2] = float((v >> 20) & 1023) / 1023.0f;
      c[3] = float(v >> 30) / 3.0f;
      break;
    }
    default:
      out[0] = 255, out[1] = 0, out[2] = 255, out[3] = 255;  // (a format not handled: all magenta)
      return;
  }
  bool nan = false, inf = false, neg = false;
  for (int i = 0; i < 3; ++i) nan |= std::isnan(c[i]), inf |= std::isinf(c[i]), neg |= c[i] < 0.0f;
  if (nan) c[0] = 1, c[1] = 0, c[2] = 1;
  else if (inf) c[0] = 0, c[1] = 1, c[2] = 1;
  else if (neg) c[0] = 1, c[1] = 1, c[2] = 0;
  auto u8 = [](float f) { return uint8_t(std::lround(std::clamp(std::isnan(f) ? 0.0f : f, 0.0f, 1.0f) * 255.0f)); };
  out[0] = u8(c[2]), out[1] = u8(c[1]), out[2] = u8(c[0]), out[3] = u8(c[3]);
}
// <path>: two 32-bit words (width, height), then BGRA rows of every <step>th texel of every <step>th row.
void WriteDump(const std::string& path, Diligent::TEXTURE_FORMAT format, const Diligent::MappedTextureSubresource& mapped,
               uint32_t width, uint32_t height, uint32_t step) {
  const uint32_t bpp = Diligent::GetTextureFormatAttribs(format).GetElementSize();
  const uint32_t w = width / step, h = height / step;
  std::vector<uint8_t> out(8 + size_t(w) * h * 4);
  std::memcpy(out.data(), &w, 4);
  std::memcpy(out.data() + 4, &h, 4);
  for (uint32_t y = 0; y < h; ++y) {
    const uint8_t* row = static_cast<const uint8_t*>(mapped.pData) + size_t(y) * step * mapped.Stride;
    uint8_t* dst = out.data() + 8 + size_t(y) * w * 4;
    for (uint32_t x = 0; x < w; ++x) TexelToBgra(format, row + size_t(x) * step * bpp, dst + x * 4);
  }
  if (FILE* f = std::fopen(path.c_str(), "wb")) {
    std::fwrite(out.data(), 1, out.size(), f);
    std::fclose(f);
  }
}
}  // namespace

// NXR_STAGE_DUMP=1 with NXR_FRAME_DUMP (a diagnosis aid, 0.4.8.6 horizon-0486): on each frame the dump writes, the
// texture given here (the scene's colour at a moment of the frame, `tag`) copied to a staging texture of its own while
// the frame is drawn (no wait: the GPU's timing is left alone), written with the frame's own dump as <n>_<tag>.bgra.
void Device::DumpStage(const char* tag, Diligent::ITexture* texture) {
  const FrameDumpConfig& config = DumpConfig();
  // Only while the burst runs: after it the copies went on every frame to the end of the run (16 Dec 2026).
  if (!config.stages || !texture || config.frames <= 0 || g_frames_dumped >= config.frames ||
      (config.on_rain && !g_frame_dump_now.load(std::memory_order_relaxed)) || frame_ % uint64_t(config.every) != 0 ||
      std::chrono::duration<double>(std::chrono::steady_clock::now() - DumpStart()).count() < config.seconds)
    return;
  const TextureDesc& desc = texture->GetDesc();
  if (desc.SampleCount > 1 || desc.Type != RESOURCE_DIM_TEX_2D) return;
  StageCopy* slot = nullptr;
  for (StageCopy& s : stages_)
    if (s.tag == tag) slot = &s;
  if (!slot) {
    if (stages_.size() >= 8) return;
    stages_.push_back({});
    slot = &stages_.back();
    slot->tag = tag;
  }
  if (!slot->staging || slot->staging->GetDesc().Width != desc.Width || slot->staging->GetDesc().Height != desc.Height ||
      slot->staging->GetDesc().Format != desc.Format) {
    TextureDesc staging = desc;
    staging.Name = "NativeXRenderer stage dump";
    staging.Usage = USAGE_STAGING;
    staging.BindFlags = BIND_NONE;
    staging.CPUAccessFlags = CPU_ACCESS_READ;
    staging.MiscFlags = MISC_TEXTURE_FLAG_NONE;
    staging.MipLevels = 1;
    staging.ArraySize = 1;
    slot->staging.Release();
    device_->CreateTexture(staging, nullptr, &slot->staging);
    if (!slot->staging) return;
  }
  CopyTextureAttribs copy(texture, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, slot->staging,
                          RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  recorder_.context()->CopyTexture(copy);
  slot->frame = frame_;
}

void Device::DumpFrame() {
  const FrameDumpConfig& config = DumpConfig();
  if (config.seconds < 0 || config.frames <= 0) return;
  const auto start = DumpStart();
  int& dumped = g_frames_dumped;
  static uint64_t seen = 0;
  if (dumped >= config.frames || (config.on_rain && !g_frame_dump_now.load(std::memory_order_relaxed)) ||
      std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() < config.seconds)
    return;
  // With the stage dumps: the frames whose number (before this present) the stages took (DumpStage).
  if (config.stages ? (frame_ - 1) % uint64_t(config.every) != 0 : seen++ % uint64_t(config.every) != 0) return;
  ITextureView* view = swap_chain_->GetCurrentBackBufferRTV();
  ITexture* back = view ? view->GetTexture() : nullptr;
  if (!back) return;
  const TextureDesc& desc = back->GetDesc();
  if (!dump_staging_ || dump_staging_->GetDesc().Width != desc.Width ||
      dump_staging_->GetDesc().Height != desc.Height) {
    TextureDesc staging = desc;
    staging.Name = "NativeXRenderer frame dump";
    staging.Usage = USAGE_STAGING;
    staging.BindFlags = BIND_NONE;
    staging.CPUAccessFlags = CPU_ACCESS_READ;
    staging.MiscFlags = MISC_TEXTURE_FLAG_NONE;
    dump_staging_.Release();
    device_->CreateTexture(staging, nullptr, &dump_staging_);
    if (!dump_staging_) return;
  }
  CopyTextureAttribs copy(back, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, dump_staging_,
                          RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context_->CopyTexture(copy);
  context_->WaitForIdle();
  MappedTextureSubresource mapped;
  context_->MapTextureSubresource(dump_staging_, 0, 0, MAP_READ, MAP_FLAG_NONE, nullptr, mapped);
  if (mapped.pData) {
    REXLOG_INFO("[native_x_renderer] frame dump {} (present {})", dumped, frame_ + 1);
    WriteDump(config.dir + "/" + std::to_string(dumped) + ".bgra", desc.Format, mapped, desc.Width, desc.Height,
              uint32_t(config.step));
  }
  context_->UnmapTextureSubresource(dump_staging_, 0, 0);
  // This frame's stages (taken while it was drawn), with the same number.
  for (StageCopy& s : stages_) {
    if (!s.staging || s.frame != frame_ - 1) continue;
    MappedTextureSubresource sm;
    context_->MapTextureSubresource(s.staging, 0, 0, MAP_READ, MAP_FLAG_NONE, nullptr, sm);
    if (sm.pData) {
      const TextureDesc& sd = s.staging->GetDesc();
      WriteDump(config.dir + "/" + std::to_string(dumped) + "_" + s.tag + ".bgra", sd.Format, sm, sd.Width, sd.Height,
                uint32_t(config.step));
    }
    context_->UnmapTextureSubresource(s.staging, 0, 0);
    s.frame = ~0ull;
  }
  if (++dumped == config.frames) REXLOG_INFO("[native_x_renderer] frame dump: {} frames in {}", dumped, config.dir);
}

#if defined(__APPLE__)
// F12 on macOS (bf report.cpp TakeScreenshot): the frame being presented, given once to the sink as 8-bit rows (the
// back buffer read as DumpFrame reads it: one wait for the GPU, on that frame only). Windows copies the window instead.
using ShotSink = void (*)(const uint8_t* pixels, uint32_t width, uint32_t height, uint32_t pitch, bool bgra);
std::atomic<ShotSink> g_shot_sink{nullptr};
void Device::TakeShot() {
  const ShotSink sink = g_shot_sink.exchange(nullptr);
  if (!sink) return;
  ITextureView* view = swap_chain_->GetCurrentBackBufferRTV();
  ITexture* back = view ? view->GetTexture() : nullptr;
  if (!back) return sink(nullptr, 0, 0, 0, false);
  const TextureDesc& desc = back->GetDesc();
  TextureDesc staging = desc;
  staging.Name = "NativeXRenderer screenshot";
  staging.Usage = USAGE_STAGING;
  staging.BindFlags = BIND_NONE;
  staging.CPUAccessFlags = CPU_ACCESS_READ;
  staging.MiscFlags = MISC_TEXTURE_FLAG_NONE;
  RefCntAutoPtr<ITexture> texture;
  device_->CreateTexture(staging, nullptr, &texture);
  if (!texture) return sink(nullptr, 0, 0, 0, false);
  CopyTextureAttribs copy(back, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, texture,
                          RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context_->CopyTexture(copy);
  context_->WaitForIdle();
  MappedTextureSubresource mapped;
  context_->MapTextureSubresource(texture, 0, 0, MAP_READ, MAP_FLAG_NONE, nullptr, mapped);
  const bool bgra = desc.Format == TEX_FORMAT_BGRA8_UNORM || desc.Format == TEX_FORMAT_BGRA8_UNORM_SRGB;
  sink(static_cast<const uint8_t*>(mapped.pData), desc.Width, desc.Height, uint32_t(mapped.Stride), bgra);
  if (mapped.pData) context_->UnmapTextureSubresource(texture, 0, 0);
}
#endif

double Device::FinishHiddenFrame() {
  context_->EnqueueSignal(frame_fence_, ++frame_);
  context_->Flush();
  context_->FinishFrame();
  device_->ReleaseStaleResources();
  return WaitForFramesInFlight();
}

void Device::ReleaseSwapChain() {
  if (!swap_chain_) return;
  if (Diligent::IDeviceContext* context = recorder_.context()) {
    context->Flush();
    context->WaitForIdle();
  }
  device_->IdleGPU();
  swap_chain_.Release();
}

double Device::WaitForFramesInFlight() {
  // NXR_FRAMES_IN_FLIGHT=1..4 (opt-linux pacing tests, 14 Dec 2026): another depth than kMaxFramesInFlight.
  static const uint64_t forced = [] {
    const char* v = std::getenv("NXR_FRAMES_IN_FLIGHT");
    const int n = v ? std::atoi(v) : 0;
    return n >= 1 && n <= 4 ? uint64_t(n) : uint64_t(0);
  }();
  uint64_t in_flight = forced ? forced : kMaxFramesInFlight;
  // D630: shallower while the game's read backs come (one queued in the last read_back_frames_ frames).
  if (!forced && read_back_depth_ && read_back_depth_ < in_flight &&
      last_read_back_frame_.load(std::memory_order_relaxed) + read_back_frames_ >= frame_) {
    in_flight = read_back_depth_;
    read_back_depth_frames_.fetch_add(1, std::memory_order_relaxed);
  }
  if (frame_ <= in_flight) return 0.0;
  auto start = std::chrono::steady_clock::now();
  frame_fence_->Wait(frame_ - in_flight);
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

}  // namespace native_x_renderer
