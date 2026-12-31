#include "pretend.h"

#include "backend.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

#if defined(__linux__)
#include <pthread.h>
#endif

namespace bf::render::backend {
namespace {

struct Card {
  bool on = false;
  bool no_d24 = false, no_formats = false, one_queue = false, one_family = false, no_sparse = false;
  bool no_extensions = false, no_options = false, no_timestamps = false, limits = false, parts = false;
  bool store = false;
  bool image_sizes = false, window_sizes = false;
  bool larger = false;  // this device's pictures say that they need more
  uint32_t api = 0;
  uint32_t driver = 0;  // VkDriverId: whose driver it says it is
  VkDeviceSize memory = 0;
  uint32_t samplers = 0;           // for one stage
  uint32_t memory_asked = 0;       // ms
  uint32_t memory_full = 0;        // s
  std::atomic<int64_t> full_from{0};    // steady clock, ns
  std::atomic<uint64_t> full_budget{0};
  uint32_t broken = 0;             // so many cards in front that make no device
  uint32_t lost_after = 0;         // the window's surface lives so many seconds
  std::atomic<int64_t> lives_until{0};
  bool images = false;                          // image_never or image_late
  uint32_t image_never = 0;                     // every so many images
  std::atomic<uint32_t> image_late{0};          // so many milliseconds
  bool wait_early = false;                      // a wait for an image comes back at once
  uint32_t signal_lost = 0, signals = 0;        // every so many signals, and those since the last loss, under `lock`
  uint32_t deaf_ms = 400;                       // and so long all others with it
  std::chrono::steady_clock::time_point deaf_until{};  // the same
  uint32_t bind_deaf = 0;           // every so many binds
  std::atomic<uint32_t> binds{0};   // all so far
  uint32_t bind_gone = 0, gone_ms = 0;  // the first bind after so many seconds, and so long all others with it
  std::chrono::steady_clock::time_point gone_from{}, gone_until{};  // under `lock`
  std::atomic<uint32_t> submit_stands{0}, present_stands{0}, acquire_stands{0};  // so many calls until one stands
  PFN_vkQueueSubmit submit = nullptr;  // the calls below them
  PFN_vkQueuePresentKHR present = nullptr;
  PFN_vkAcquireNextImageKHR acquire = nullptr;
  std::atomic<uint32_t> stands_ms{0};  // how long it stands, 0 for good
  std::atomic<bool> come_back{false}, seen{false}, screen_off{false}, no_watch{false};
  uint32_t late_left = UINT32_MAX;              // so many images more, under `lock`
  std::atomic<uint32_t> lose{0};                // the next so many images too
  std::atomic<uint64_t> images_given{0}, images_lost{0};
  std::vector<VkFence> instead;                 // what the driver signals for them, under `lock`
  std::map<VkFence, std::chrono::steady_clock::time_point> late;  // under `lock`
  std::atomic<uint32_t> fails{0};  // the next so many vkCreateDevice: the cards are tried in the order of the list
  Functions real;    // the instance's
  Functions device;  // the device's
  VkPhysicalDeviceMemoryProperties types{};
  std::mutex lock;
  std::map<VkDeviceMemory, VkDeviceSize> held;
  VkDeviceSize held_bytes = 0;
  std::atomic<uint64_t> refused{0};
  uint32_t write_ms = 0;  // so long the driver writes a new pipeline to the disk
  std::mutex writing;     // and holds this meanwhile
  std::atomic<uint64_t> waits{0};
};
Card g_card;

void refuse(const char* what, uint64_t asked, uint64_t most) {
  if (g_card.refused.fetch_add(1) < 40)
    log(2, "another card would refuse: %s, %llu asked, %llu allowed", what, (unsigned long long)asked,
        (unsigned long long)most);
}

// The least that a desktop card of the last ten years gives, each value from the reports that its maker's drivers give
// (AMD: atoms of 128 bytes and images of 16384; Intel: 64 bytes for storage buffers; NVIDIA up to 2016: 256 bytes for
// constants). GUESS where a report was not at hand; never less than the Vulkan specification promises.
void shrink(VkPhysicalDeviceLimits& l) {
  auto most = [](auto& value, auto limit) { value = std::min<std::remove_reference_t<decltype(value)>>(value, limit); };
  auto least = [](auto& value, auto limit) { value = std::max<std::remove_reference_t<decltype(value)>>(value, limit); };
  most(l.maxPushConstantsSize, 128u);
  most(l.maxImageDimension2D, 16384u);
  most(l.maxImageDimension3D, 2048u);
  most(l.maxImageArrayLayers, 2048u);
  most(l.maxFramebufferWidth, 16384u);
  most(l.maxFramebufferHeight, 16384u);
  most(l.maxUniformBufferRange, 65536u);
  most(l.maxStorageBufferRange, g_card.parts ? 1u << 27 : 1u << 30);
  most(l.maxSamplerAllocationCount, 4000u);
  most(l.maxMemoryAllocationCount, 4096u);
  most(l.maxBoundDescriptorSets, 8u);
  most(l.maxPerStageDescriptorSamplers, 64u);
  most(l.maxPerStageDescriptorUniformBuffers, 14u);
  most(l.maxPerStageDescriptorStorageBuffers, 64u);
  most(l.maxPerStageDescriptorSampledImages, 200u);
  most(l.maxPerStageDescriptorStorageImages, 16u);
  most(l.maxPerStageResources, 200u);
  most(l.maxDescriptorSetUniformBuffersDynamic, 8u);
  most(l.maxDescriptorSetStorageBuffersDynamic, 8u);
  most(l.maxVertexInputBindings, 28u);
  most(l.maxSamplerLodBias, 15.0f);
  most(l.maxComputeWorkGroupInvocations, 1024u);
  most(l.maxComputeSharedMemorySize, 32768u);
  least(l.minUniformBufferOffsetAlignment, VkDeviceSize(256));
  least(l.minStorageBufferOffsetAlignment, VkDeviceSize(64));
  least(l.minTexelBufferOffsetAlignment, VkDeviceSize(64));
  least(l.nonCoherentAtomSize, VkDeviceSize(256));
}

void VKAPI_CALL get_properties(VkPhysicalDevice device, VkPhysicalDeviceProperties* out) {
  g_card.real.vkGetPhysicalDeviceProperties(device, out);
  if (g_card.api) out->apiVersion = std::min(out->apiVersion, g_card.api);
  if (g_card.limits) shrink(out->limits);
  if (uint32_t& most = out->limits.maxPerStageDescriptorSamplers; g_card.samplers) most = std::min(most, g_card.samplers);
  if (g_card.no_timestamps) out->limits.timestampComputeAndGraphics = VK_FALSE;
  if (g_card.no_sparse) out->sparseProperties = VkPhysicalDeviceSparseProperties{};
}

void VKAPI_CALL get_properties_2(VkPhysicalDevice device, VkPhysicalDeviceProperties2* out) {
  g_card.real.vkGetPhysicalDeviceProperties2(device, out);
  get_properties(device, &out->properties);
  if (!g_card.driver) return;
  for (auto* s = static_cast<VkBaseOutStructure*>(out->pNext); s; s = s->pNext) {
    if (s->sType != VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES) continue;
    reinterpret_cast<VkPhysicalDeviceDriverProperties*>(s)->driverID = VkDriverId(g_card.driver);
  }
}

void shrink(VkPhysicalDeviceFeatures& f) {
  if (g_card.no_sparse) f.sparseBinding = f.sparseResidencyBuffer = VK_FALSE;
  if (!g_card.no_options) return;
  f.depthClamp = f.depthBiasClamp = f.fillModeNonSolid = f.occlusionQueryPrecise = VK_FALSE;
  f.samplerAnisotropy = f.geometryShader = f.dualSrcBlend = f.shaderClipDistance = VK_FALSE;
  f.vertexPipelineStoresAndAtomics = f.fragmentStoresAndAtomics = f.fullDrawIndexUint32 = VK_FALSE;
}

void VKAPI_CALL get_features(VkPhysicalDevice device, VkPhysicalDeviceFeatures* out) {
  g_card.real.vkGetPhysicalDeviceFeatures(device, out);
  shrink(*out);
}

void VKAPI_CALL get_features_2(VkPhysicalDevice device, VkPhysicalDeviceFeatures2* out) {
  g_card.real.vkGetPhysicalDeviceFeatures2(device, out);
  shrink(out->features);
  if (!g_card.no_options) return;
  for (auto* s = static_cast<VkBaseOutStructure*>(out->pNext); s; s = s->pNext) {
    if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES) {
      auto* f = reinterpret_cast<VkPhysicalDeviceVulkan12Features*>(s);
      f->timelineSemaphore = f->hostQueryReset = f->shaderFloat16 = VK_FALSE;
    } else if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES) {
      auto* f = reinterpret_cast<VkPhysicalDeviceVulkan13Features*>(s);
      f->dynamicRendering = f->synchronization2 = VK_FALSE;
    } else if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT_CONTROLS_2_FEATURES_KHR) {
      reinterpret_cast<VkPhysicalDeviceShaderFloatControls2FeaturesKHR*>(s)->shaderFloatControls2 = VK_FALSE;
    }
  }
}

void VKAPI_CALL get_families(VkPhysicalDevice device, uint32_t* count, VkQueueFamilyProperties* out) {
  uint32_t all = 0;
  g_card.real.vkGetPhysicalDeviceQueueFamilyProperties(device, &all, nullptr);
  std::vector<VkQueueFamilyProperties> list(all);
  g_card.real.vkGetPhysicalDeviceQueueFamilyProperties(device, &all, list.data());
  if (g_card.one_family && all) list.resize(1);  // the first one draws on every driver known
  for (VkQueueFamilyProperties& f : list) {
    if (g_card.one_queue) f.queueCount = std::min(f.queueCount, 1u);
    if (g_card.no_timestamps) f.timestampValidBits = 0;
    if (g_card.no_sparse) f.queueFlags &= ~VkQueueFlags(VK_QUEUE_SPARSE_BINDING_BIT);
  }
  if (!out) {
    *count = uint32_t(list.size());
    return;
  }
  *count = std::min(*count, uint32_t(list.size()));
  std::copy_n(list.begin(), *count, out);
}

bool unknown_format(VkFormat format) {
  if (g_card.no_formats && (format == VK_FORMAT_A2R10G10B10_UNORM_PACK32 || format == VK_FORMAT_R16G16_SNORM))
    return true;
  return g_card.no_d24 && (format == VK_FORMAT_D24_UNORM_S8_UINT || format == VK_FORMAT_X8_D24_UNORM_PACK32);
}

void VKAPI_CALL get_format(VkPhysicalDevice device, VkFormat format, VkFormatProperties* out) {
  g_card.real.vkGetPhysicalDeviceFormatProperties(device, format, out);
  if (unknown_format(format)) *out = VkFormatProperties{};
}

VkResult VKAPI_CALL get_image_format(VkPhysicalDevice device, VkFormat format, VkImageType type, VkImageTiling tiling,
                                     VkImageUsageFlags usage, VkImageCreateFlags flags, VkImageFormatProperties* out) {
  if (unknown_format(format)) {
    *out = VkImageFormatProperties{};
    return VK_ERROR_FORMAT_NOT_SUPPORTED;
  }
  return g_card.real.vkGetPhysicalDeviceImageFormatProperties(device, format, type, tiling, usage, flags, out);
}

VkResult VKAPI_CALL get_extensions(VkPhysicalDevice device, const char* layer, uint32_t* count,
                                   VkExtensionProperties* out) {
  if (!g_card.no_extensions || layer)
    return g_card.real.vkEnumerateDeviceExtensionProperties(device, layer, count, out);
  uint32_t all = 0;
  g_card.real.vkEnumerateDeviceExtensionProperties(device, nullptr, &all, nullptr);
  std::vector<VkExtensionProperties> list(all);
  g_card.real.vkEnumerateDeviceExtensionProperties(device, nullptr, &all, list.data());
  std::erase_if(list, [](const VkExtensionProperties& e) {
    return std::strcmp(e.extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME) != 0;
  });
  if (!out) {
    *count = uint32_t(list.size());
    return VK_SUCCESS;
  }
  *count = std::min(*count, uint32_t(list.size()));
  std::copy_n(list.begin(), *count, out);
  return VK_SUCCESS;
}

void shrink(VkPhysicalDeviceMemoryProperties& m) {
  if (!g_card.memory) return;
  for (uint32_t h = 0; h < m.memoryHeapCount; ++h)
    if (m.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
      m.memoryHeaps[h].size = std::min(m.memoryHeaps[h].size, g_card.memory);
}

void VKAPI_CALL get_memory(VkPhysicalDevice device, VkPhysicalDeviceMemoryProperties* out) {
  g_card.real.vkGetPhysicalDeviceMemoryProperties(device, out);
  shrink(*out);
}

void VKAPI_CALL get_memory_2(VkPhysicalDevice device, VkPhysicalDeviceMemoryProperties2* out) {
  g_card.real.vkGetPhysicalDeviceMemoryProperties2(device, out);
  if (g_card.memory_asked && out->pNext) std::this_thread::sleep_for(std::chrono::milliseconds(g_card.memory_asked));
  shrink(out->memoryProperties);
  const bool full = g_card.memory_full && out->pNext && std::chrono::steady_clock::now().time_since_epoch().count() >= g_card.full_from.load();
  if (!g_card.memory && !full) return;
  for (auto* s = static_cast<VkBaseOutStructure*>(out->pNext); s; s = s->pNext) {
    if (s->sType != VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT) continue;
    auto* b = reinterpret_cast<VkPhysicalDeviceMemoryBudgetPropertiesEXT*>(s);
    for (uint32_t h = 0; h < out->memoryProperties.memoryHeapCount; ++h) {
      if (!(out->memoryProperties.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)) continue;
      if (g_card.memory) b->heapBudget[h] = std::min(b->heapBudget[h], g_card.memory);
      if (!full) continue;
      uint64_t none = 0;
      if (g_card.full_budget.compare_exchange_strong(none, b->heapUsage[h] / 10 * 9))
        log(1, "a test: another program takes the card, ours uses %llu MB and may have %llu from now on", (unsigned long long)(b->heapUsage[h] >> 20),
            (unsigned long long)(b->heapUsage[h] / 10 * 9 >> 20));
      b->heapBudget[h] = std::min<VkDeviceSize>(b->heapBudget[h], g_card.full_budget.load());
    }
  }
}

VkResult VKAPI_CALL enumerate(VkInstance instance, uint32_t* count, VkPhysicalDevice* out) {
  uint32_t all = 0;
  g_card.real.vkEnumeratePhysicalDevices(instance, &all, nullptr);
  std::vector<VkPhysicalDevice> list(all);
  g_card.real.vkEnumeratePhysicalDevices(instance, &all, list.data());
  if (!list.empty()) list.insert(list.begin(), g_card.broken, VkPhysicalDevice(list.front()));
  if (!out) {
    *count = uint32_t(list.size());
    return VK_SUCCESS;
  }
  g_card.fails = g_card.broken;
  *count = std::min(*count, uint32_t(list.size()));
  std::copy_n(list.begin(), *count, out);
  return VK_SUCCESS;
}

void VKAPI_CALL image_needs(VkDevice device, VkImage image, VkMemoryRequirements* out) {
  g_card.device.vkGetImageMemoryRequirements(device, image, out);
  if (g_card.larger) out->size += 65536;
}

VkResult VKAPI_CALL create_device(VkPhysicalDevice device, const VkDeviceCreateInfo* info,
                                  const VkAllocationCallbacks* callbacks, VkDevice* out) {
  if (g_card.fails) {
    --g_card.fails;
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  g_card.real.vkGetPhysicalDeviceMemoryProperties(device, &g_card.types);
  bool exact = false, window = false;
  for (auto* p = static_cast<const VkBaseInStructure*>(info->pNext); p; p = p->pNext)
    if (p->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES)
      exact = reinterpret_cast<const VkPhysicalDeviceVulkan13Features*>(p)->maintenance4 == VK_TRUE;
  for (uint32_t i = 0; i < info->enabledExtensionCount; ++i)
    window = window || !std::strcmp(info->ppEnabledExtensionNames[i], VK_KHR_SWAPCHAIN_EXTENSION_NAME);
  g_card.larger = (g_card.image_sizes && !exact) || (g_card.window_sizes && window);
  return g_card.real.vkCreateDevice(device, info, callbacks, out);
}

// ---- the window's surface ----

#if defined(BF_VK_WIN32)
int64_t seconds_now() {
  return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

VkResult VKAPI_CALL make_surface(VkInstance instance, const VkWin32SurfaceCreateInfoKHR* info,
                                 const VkAllocationCallbacks* callbacks, VkSurfaceKHR* out) {
  g_card.lives_until = seconds_now() + g_card.lost_after;
  return g_card.real.vkCreateWin32SurfaceKHR(instance, info, callbacks, out);
}

VkResult VKAPI_CALL present(VkQueue queue, const VkPresentInfoKHR* info) {
  if (seconds_now() >= g_card.lives_until) return VK_ERROR_SURFACE_LOST_KHR;
  return g_card.device.vkQueuePresentKHR(queue, info);
}
#endif

// ---- the device's ----

// An image that never comes: the driver signals a fence of ours for it, and what the program waits for stays as it is.
VkResult VKAPI_CALL acquire(VkDevice device, VkSwapchainKHR chain, uint64_t timeout, VkSemaphore semaphore, VkFence fence,
                            uint32_t* index) {
  const Functions& real = g_card.device;
  if (g_card.lost_after && std::chrono::duration_cast<std::chrono::seconds>(
                               std::chrono::steady_clock::now().time_since_epoch()).count() >= g_card.lives_until)
    return VK_ERROR_SURFACE_LOST_KHR;
  const bool never = g_card.lose.load() || (g_card.image_never && (g_card.images_given + 1) % g_card.image_never == 0);
  VkFence instead = VK_NULL_HANDLE;
  if (never) {
    const VkFenceCreateInfo info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    real.vkCreateFence(device, &info, nullptr, &instead);
  }
  const VkResult r = real.vkAcquireNextImageKHR(device, chain, timeout, never ? VkSemaphore(VK_NULL_HANDLE) : semaphore,
                                                never ? instead : fence, index);
  if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) {
    if (instead) real.vkDestroyFence(device, instead, nullptr);
    return r;
  }
  ++g_card.images_given;
  std::lock_guard<std::mutex> hold(g_card.lock);
  g_card.late.erase(fence);  // a fence of a swap chain that is gone may have had this handle
  if (never) {
    if (g_card.lose.load()) --g_card.lose;
    ++g_card.images_lost;
    g_card.instead.push_back(instead);
    log(1, "another card: image %u of the window, the %llu. that was asked for, never comes", *index,
        (unsigned long long)g_card.images_given.load());
  } else if (const uint32_t late = g_card.image_late.load(); fence && late && g_card.late_left) {
    --g_card.late_left;
    g_card.late[fence] = std::chrono::steady_clock::now() + std::chrono::milliseconds(late);
  }
  return r;
}

// How long the fence still tells nothing.
std::chrono::nanoseconds late_by(VkFence fence) {
  std::lock_guard<std::mutex> hold(g_card.lock);
  const auto found = g_card.late.find(fence);
  if (found == g_card.late.end()) return std::chrono::nanoseconds(0);
  return std::max<std::chrono::nanoseconds>(found->second - std::chrono::steady_clock::now(), std::chrono::nanoseconds(0));
}

VkResult VKAPI_CALL fence_status(VkDevice device, VkFence fence) {
  return late_by(fence).count() ? VK_NOT_READY : g_card.device.vkGetFenceStatus(device, fence);
}

VkResult VKAPI_CALL wait_fences(VkDevice device, uint32_t count, const VkFence* fences, VkBool32 all, uint64_t timeout) {
  const std::chrono::nanoseconds late = count == 1 ? late_by(*fences) : std::chrono::nanoseconds(0);
  if (late.count()) {
    if (g_card.wait_early && timeout) return VK_TIMEOUT;
    const bool within = timeout > uint64_t(late.count());
    std::this_thread::sleep_for(within ? late : std::chrono::nanoseconds(timeout));
    if (!within) return VK_TIMEOUT;
  }
  return g_card.device.vkWaitForFences(device, count, fences, all, timeout);
}

// A signal that the driver takes and forgets, and all others for some time with it: else the next one, which is higher,
// makes it good.
// The values far ahead at the end of a stop (Queue::let_go) are heard: a process that ends while the real card stands can stay
// behind until the PC starts again.
VkResult VKAPI_CALL signal(VkDevice device, const VkSemaphoreSignalInfo* info) {
  if (info->value < kFarAhead) {
    std::lock_guard<std::mutex> hold(g_card.lock);
    const auto now = std::chrono::steady_clock::now();
    if (now < g_card.deaf_until) return VK_SUCCESS;
    if (++g_card.signals >= g_card.signal_lost) {
      g_card.signals = 0;
      g_card.deaf_until = now + std::chrono::milliseconds(g_card.deaf_ms);
      log(1, "another card: the signal %llu of a semaphore is lost", (unsigned long long)info->value);
      return VK_SUCCESS;
    }
  }
  return g_card.device.vkSignalSemaphore(device, info);
}

// Memory that is bound, and the semaphore never says so. The fence does. Or a bind that the driver takes and never makes.
VkResult VKAPI_CALL bind_sparse(VkQueue queue, uint32_t count, const VkBindSparseInfo* infos, VkFence fence) {
  const uint32_t number = ++g_card.binds;
  if (g_card.bind_gone) {
    std::lock_guard<std::mutex> hold(g_card.lock);
    const auto now = std::chrono::steady_clock::now();
    const bool first = g_card.gone_until.time_since_epoch().count() == 0 && now >= g_card.gone_from;
    if (first) g_card.gone_until = now + std::chrono::milliseconds(g_card.gone_ms);
    if (first || now < g_card.gone_until) {
      log(1, "another card: bind %u never comes", number);
      return VK_SUCCESS;
    }
  }
  if (count != 1 || !g_card.bind_deaf || number % g_card.bind_deaf) return g_card.device.vkQueueBindSparse(queue, count, infos, fence);
  VkBindSparseInfo info = *infos;
  info.signalSemaphoreCount = 0;
  info.pNext = nullptr;
  log(1, "another card: bind %u is done, and its semaphore does not say so", number);
  return g_card.device.vkQueueBindSparse(queue, 1, &info, fence);
}

// Counts the calls of one kind, and does not come back from the one asked for. True when it did for a test's end.
bool stands(std::atomic<uint32_t>& left, const char* what) {
  if (!left.load() || left.fetch_sub(1) != 1 || g_card.come_back.load()) return false;
  log(1, "another card: this %s does not come back", what);
  const auto begin = std::chrono::steady_clock::now();
  const std::chrono::milliseconds most(g_card.stands_ms.load());
  while (!g_card.come_back.load()) {
    if (most.count() && std::chrono::steady_clock::now() - begin >= most) return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  return true;
}
VkResult VKAPI_CALL submit_or_stand(VkQueue queue, uint32_t count, const VkSubmitInfo* infos, VkFence fence) {
  return stands(g_card.submit_stands, "vkQueueSubmit") ? VK_ERROR_DEVICE_LOST : g_card.submit(queue, count, infos, fence);
}
VkResult VKAPI_CALL present_or_stand(VkQueue queue, const VkPresentInfoKHR* info) {
  return stands(g_card.present_stands, "vkQueuePresentKHR") ? VK_ERROR_DEVICE_LOST : g_card.present(queue, info);
}
VkResult VKAPI_CALL acquire_or_stand(VkDevice device, VkSwapchainKHR chain, uint64_t timeout, VkSemaphore semaphore,
                                     VkFence fence, uint32_t* index) {
  return stands(g_card.acquire_stands, "vkAcquireNextImageKHR")
             ? VK_ERROR_DEVICE_LOST
             : g_card.acquire(device, chain, timeout, semaphore, fence, index);
}

void VKAPI_CALL destroy_device(VkDevice device, const VkAllocationCallbacks* callbacks) {
  for (VkFence fence : g_card.instead) g_card.device.vkDestroyFence(device, fence, nullptr);
  g_card.instead.clear();
  g_card.late.clear();
  g_card.device.vkDestroyDevice(device, callbacks);
}

bool on_card(uint32_t type) {
  return g_card.types.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
}

VkResult VKAPI_CALL allocate(VkDevice device, const VkMemoryAllocateInfo* info, const VkAllocationCallbacks* callbacks,
                             VkDeviceMemory* out) {
  std::lock_guard<std::mutex> hold(g_card.lock);
  const bool counted = on_card(info->memoryTypeIndex);
  if (g_card.memory && counted && g_card.held_bytes + info->allocationSize > g_card.memory)
    return VK_ERROR_OUT_OF_DEVICE_MEMORY;
  const VkResult made = g_card.device.vkAllocateMemory(device, info, callbacks, out);
  if (made == VK_SUCCESS && counted) {
    g_card.held[*out] = info->allocationSize;
    g_card.held_bytes += info->allocationSize;
  }
  return made;
}

void VKAPI_CALL free_memory(VkDevice device, VkDeviceMemory memory, const VkAllocationCallbacks* callbacks) {
  std::lock_guard<std::mutex> hold(g_card.lock);
  if (const auto at = g_card.held.find(memory); at != g_card.held.end()) {
    g_card.held_bytes -= at->second;
    g_card.held.erase(at);
  }
  g_card.device.vkFreeMemory(device, memory, callbacks);
}

const VkPhysicalDeviceLimits& limits() {
  static const VkPhysicalDeviceLimits least = [] {
    VkPhysicalDeviceLimits l{};
    std::memset(&l, 0, sizeof(l));
    // `most` of nothing stays nothing, so the values are asked of the largest card there could be.
    l.maxPushConstantsSize = l.maxImageDimension2D = l.maxUniformBufferRange = l.maxStorageBufferRange = ~0u;
    l.maxBoundDescriptorSets = l.maxPerStageDescriptorSamplers = l.maxPerStageDescriptorUniformBuffers = ~0u;
    l.maxPerStageDescriptorStorageBuffers = l.maxPerStageDescriptorSampledImages = ~0u;
    l.maxPerStageDescriptorStorageImages = l.maxPerStageResources = l.maxVertexInputBindings = ~0u;
    l.maxDescriptorSetUniformBuffersDynamic = l.maxDescriptorSetStorageBuffersDynamic = ~0u;
    shrink(l);
    return l;
  }();
  return least;
}

VkResult VKAPI_CALL pipeline_layout(VkDevice device, const VkPipelineLayoutCreateInfo* info,
                                    const VkAllocationCallbacks* callbacks, VkPipelineLayout* out) {
  for (uint32_t i = 0; i < info->pushConstantRangeCount; ++i) {
    const uint32_t end = info->pPushConstantRanges[i].offset + info->pPushConstantRanges[i].size;
    if (end > limits().maxPushConstantsSize) {
      refuse("push constants", end, limits().maxPushConstantsSize);
      return VK_ERROR_INITIALIZATION_FAILED;
    }
  }
  if (info->setLayoutCount > limits().maxBoundDescriptorSets)
    refuse("descriptor sets of a pipeline", info->setLayoutCount, limits().maxBoundDescriptorSets);
  return g_card.device.vkCreatePipelineLayout(device, info, callbacks, out);
}

VkResult VKAPI_CALL set_layout(VkDevice device, const VkDescriptorSetLayoutCreateInfo* info,
                               const VkAllocationCallbacks* callbacks, VkDescriptorSetLayout* out) {
  uint32_t count[11] = {}, all = 0;
  for (uint32_t i = 0; i < info->bindingCount; ++i) {
    const VkDescriptorSetLayoutBinding& b = info->pBindings[i];
    if (b.descriptorType < 11) count[b.descriptorType] += b.descriptorCount;
    all += b.descriptorCount;
  }
  const VkPhysicalDeviceLimits& l = limits();
  auto check = [](const char* what, uint32_t asked, uint32_t most) {
    if (asked > most) refuse(what, asked, most);
  };
  const uint32_t both = count[VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER];
  check("samplers of a set (kMostSamplers is the number that the log names)", count[VK_DESCRIPTOR_TYPE_SAMPLER] + both,
        kMostSamplers);
  check("textures of a set", count[VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE] + both, l.maxPerStageDescriptorSampledImages);
  check("storage images of a set", count[VK_DESCRIPTOR_TYPE_STORAGE_IMAGE], l.maxPerStageDescriptorStorageImages);
  check("constant buffers of a set",
        count[VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER] + count[VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC],
        l.maxPerStageDescriptorUniformBuffers);
  check("moving constant buffers of a set", count[VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC],
        l.maxDescriptorSetUniformBuffersDynamic);
  check("moving storage buffers of a set", count[VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC],
        l.maxDescriptorSetStorageBuffersDynamic);
  check("resources of a set", all, l.maxPerStageResources);
  return g_card.device.vkCreateDescriptorSetLayout(device, info, callbacks, out);
}

void VKAPI_CALL update_sets(VkDevice device, uint32_t count, const VkWriteDescriptorSet* writes, uint32_t copies,
                            const VkCopyDescriptorSet* from) {
  const VkPhysicalDeviceLimits& l = limits();
  for (uint32_t i = 0; i < count; ++i) {
    const VkWriteDescriptorSet& w = writes[i];
    const bool constants = w.descriptorType == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER ||
                           w.descriptorType == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    const bool storage = w.descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER ||
                         w.descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC;
    if (!constants && !storage) continue;
    const VkDeviceSize step = constants ? l.minUniformBufferOffsetAlignment : l.minStorageBufferOffsetAlignment;
    const VkDeviceSize most = constants ? l.maxUniformBufferRange : l.maxStorageBufferRange;
    for (uint32_t j = 0; j < w.descriptorCount; ++j) {
      const VkDescriptorBufferInfo& b = w.pBufferInfo[j];
      if (b.offset % step) refuse(constants ? "a constant buffer's place" : "a storage buffer's place", b.offset, step);
      if (b.range != VK_WHOLE_SIZE && b.range > most)
        refuse(constants ? "a constant buffer's size" : "a storage buffer's size", b.range, most);
    }
  }
  g_card.device.vkUpdateDescriptorSets(device, count, writes, copies, from);
}

// The type of the buffer is not known here: a place that suits neither kind is refused.
void VKAPI_CALL bind_sets(VkCommandBuffer cmd, VkPipelineBindPoint point, VkPipelineLayout layout, uint32_t first,
                          uint32_t count, const VkDescriptorSet* sets, uint32_t offsets, const uint32_t* offset) {
  for (uint32_t i = 0; i < offsets; ++i)
    if (offset[i] % limits().minStorageBufferOffsetAlignment)
      refuse("a moving buffer's place", offset[i], limits().minStorageBufferOffsetAlignment);
  g_card.device.vkCmdBindDescriptorSets(cmd, point, layout, first, count, sets, offsets, offset);
}

VkResult VKAPI_CALL create_image(VkDevice device, const VkImageCreateInfo* info, const VkAllocationCallbacks* callbacks,
                                 VkImage* out) {
  if (unknown_format(info->format)) {
    refuse("an image of a format it does not have", info->format, 0);
    return VK_ERROR_FORMAT_NOT_SUPPORTED;
  }
  if (g_card.limits && std::max(info->extent.width, info->extent.height) > limits().maxImageDimension2D)
    refuse("an image's size", std::max(info->extent.width, info->extent.height), limits().maxImageDimension2D);
  return g_card.device.vkCreateImage(device, info, callbacks, out);
}

VkResult VKAPI_CALL flush(VkDevice device, uint32_t count, const VkMappedMemoryRange* ranges) {
  for (uint32_t i = 0; i < count; ++i)
    if (ranges[i].offset % limits().nonCoherentAtomSize)
      refuse("a flush's place", ranges[i].offset, limits().nonCoherentAtomSize);
  return g_card.device.vkFlushMappedMemoryRanges(device, count, ranges);
}

// ---- the driver's store ----

std::string name_of_this_thread() {
  std::string name;
#if defined(_WIN32)
  wchar_t* wide = nullptr;
  if (SUCCEEDED(GetThreadDescription(GetCurrentThread(), &wide)) && wide) {
    for (const wchar_t* c = wide; *c; ++c) name += *c < 128 ? char(*c) : '?';
    LocalFree(wide);
  }
#elif defined(__linux__)
  char part[16] = {};
  pthread_getname_np(pthread_self(), part, sizeof(part));
  name = part;
#endif
  return name;
}

// NVIDIA's driver holds one lock while it writes what it compiled to the disk (docs/r2d/platform.md, "The driver's
// lock"). The functions below wait for it, so a thread that a frame waits for must call none of them.
void waits_for_store(const char* what) {
  const auto begin = std::chrono::steady_clock::now();
  { std::lock_guard<std::mutex> hold(g_card.writing); }
  const std::string name = name_of_this_thread();
  if (name != "BF Draw" && name != "BF Calls" && name != "BF Present" && name != "Main XThread") return;
  if (g_card.waits.fetch_add(1) < 40) {
    const std::chrono::duration<double, std::milli> stood = std::chrono::steady_clock::now() - begin;
    log(2, "the driver's store: %s called %s, which waits while the driver writes to the disk (%.1f ms)", name.c_str(),
        what, stood.count());
  }
}

template <typename Make>
VkResult made_pipeline(const char* what, Make make) {
  waits_for_store(what);
  const VkResult result = make();
  if (g_card.write_ms) {
    std::lock_guard<std::mutex> hold(g_card.writing);
    std::this_thread::sleep_for(std::chrono::milliseconds(g_card.write_ms));
  }
  return result;
}

VkResult VKAPI_CALL graphics_pipelines(VkDevice device, VkPipelineCache cache, uint32_t count,
                                       const VkGraphicsPipelineCreateInfo* info, const VkAllocationCallbacks* callbacks,
                                       VkPipeline* out) {
  return made_pipeline("vkCreateGraphicsPipelines", [&] {
    return g_card.device.vkCreateGraphicsPipelines(device, cache, count, info, callbacks, out);
  });
}
VkResult VKAPI_CALL compute_pipelines(VkDevice device, VkPipelineCache cache, uint32_t count,
                                      const VkComputePipelineCreateInfo* info, const VkAllocationCallbacks* callbacks,
                                      VkPipeline* out) {
  return made_pipeline("vkCreateComputePipelines", [&] {
    return g_card.device.vkCreateComputePipelines(device, cache, count, info, callbacks, out);
  });
}
VkResult VKAPI_CALL create_cache(VkDevice device, const VkPipelineCacheCreateInfo* info,
                                 const VkAllocationCallbacks* callbacks, VkPipelineCache* out) {
  waits_for_store("vkCreatePipelineCache");
  return g_card.device.vkCreatePipelineCache(device, info, callbacks, out);
}
VkResult VKAPI_CALL cache_data(VkDevice device, VkPipelineCache cache, size_t* size, void* data) {
  waits_for_store("vkGetPipelineCacheData");
  return g_card.device.vkGetPipelineCacheData(device, cache, size, data);
}
void VKAPI_CALL destroy_cache(VkDevice device, VkPipelineCache cache, const VkAllocationCallbacks* callbacks) {
  waits_for_store("vkDestroyPipelineCache");
  g_card.device.vkDestroyPipelineCache(device, cache, callbacks);
}
void VKAPI_CALL destroy_pipeline(VkDevice device, VkPipeline pipeline, const VkAllocationCallbacks* callbacks) {
  waits_for_store("vkDestroyPipeline");
  g_card.device.vkDestroyPipeline(device, pipeline, callbacks);
}
VkResult VKAPI_CALL create_layout(VkDevice device, const VkPipelineLayoutCreateInfo* info,
                                  const VkAllocationCallbacks* callbacks, VkPipelineLayout* out) {
  waits_for_store("vkCreatePipelineLayout");
  return g_card.limits ? pipeline_layout(device, info, callbacks, out)
                       : g_card.device.vkCreatePipelineLayout(device, info, callbacks, out);
}
void VKAPI_CALL destroy_layout(VkDevice device, VkPipelineLayout layout, const VkAllocationCallbacks* callbacks) {
  waits_for_store("vkDestroyPipelineLayout");
  g_card.device.vkDestroyPipelineLayout(device, layout, callbacks);
}

}  // namespace

bool pretend(Functions& fn, const std::string& words, std::string* error) {
  if (words.empty()) return true;
  Card& c = g_card;
  c.on = false;
  c.no_d24 = c.no_formats = c.one_queue = c.one_family = c.no_sparse = c.no_extensions = false;
  c.no_options = c.no_timestamps = c.limits = c.parts = c.store = false;
  c.api = 0;
  c.driver = 0;
  c.memory = c.memory_asked = c.memory_full = 0;
  c.full_budget = 0;
  c.broken = c.lost_after = c.write_ms = c.image_never = c.signal_lost = c.signals = 0;
  c.bind_deaf = c.bind_gone = c.gone_ms = 0;
  c.binds = 0;
  c.gone_until = {};
  c.submit_stands = c.present_stands = c.acquire_stands = 0;
  c.come_back = c.seen = c.no_watch = false;
  c.deaf_ms = 400;
  c.deaf_until = {};
  c.image_late = 0;
  c.wait_early = false;
  c.late_left = UINT32_MAX;
  c.images = false;
  c.lose = 0;
  c.fails = 0;
  c.stands_ms = 0;
  c.screen_off = false;
  size_t at = 0;
  while (at <= words.size()) {
    const size_t end = std::min(words.find(',', at), words.size());
    const std::string word = words.substr(at, end - at);
    at = end + 1;
    if (word == "no_d24") c.no_d24 = true;
    else if (word == "no_formats") c.no_formats = true;
    else if (word == "one_queue") c.one_queue = true;
    else if (word == "one_family") c.one_family = c.one_queue = true;
    else if (word == "no_sparse") c.no_sparse = true;
    else if (word == "no_extensions") c.no_extensions = true;
    else if (word == "no_options") c.no_options = true;
    else if (word == "no_timestamps") c.no_timestamps = true;
    else if (word == "limits") c.limits = true;
    else if (word == "parts") c.limits = c.parts = true;
    else if (word == "api=1.1") c.api = VK_API_VERSION_1_1;
    else if (word == "api=1.2") c.api = VK_API_VERSION_1_2;
    else if (word.rfind("memory=", 0) == 0) c.memory = VkDeviceSize(std::strtoull(word.c_str() + 7, nullptr, 10)) << 20;
    else if (word.rfind("memory_full=", 0) == 0) c.memory_full = uint32_t(std::strtoul(word.c_str() + 12, nullptr, 10));
    else if (word.rfind("memory_asked=", 0) == 0) c.memory_asked = uint32_t(std::strtoul(word.c_str() + 13, nullptr, 10));
    else if (word.rfind("samplers=", 0) == 0) c.samplers = uint32_t(std::strtoul(word.c_str() + 9, nullptr, 10));
    else if (word.rfind("broken=", 0) == 0) c.broken = uint32_t(std::strtoul(word.c_str() + 7, nullptr, 10));
    else if (word.rfind("lost=", 0) == 0) c.lost_after = uint32_t(std::strtoul(word.c_str() + 5, nullptr, 10));
    else if (word.rfind("image_never=", 0) == 0)
      c.images = true, c.image_never = uint32_t(std::strtoul(word.c_str() + 12, nullptr, 10));
    else if (word == "wait_early") c.wait_early = c.images = true;
    else if (word.rfind("image_late=", 0) == 0)
      c.images = true, c.image_late = uint32_t(std::strtoul(word.c_str() + 11, nullptr, 10));
    else if (word.rfind("signal_lost=", 0) == 0) c.signal_lost = uint32_t(std::strtoul(word.c_str() + 12, nullptr, 10));
    else if (word.rfind("bind_deaf=", 0) == 0) c.bind_deaf = uint32_t(std::strtoul(word.c_str() + 10, nullptr, 10));
    else if (word.rfind("bind_gone=", 0) == 0) c.bind_gone = uint32_t(std::strtoul(word.c_str() + 10, nullptr, 10));
    else if (word.rfind("bind_gone_ms=", 0) == 0) c.gone_ms = uint32_t(std::strtoul(word.c_str() + 13, nullptr, 10));
    else if (word.rfind("signal_deaf=", 0) == 0) c.deaf_ms = uint32_t(std::strtoul(word.c_str() + 12, nullptr, 10));
    else if (word.rfind("submit_stands=", 0) == 0) c.submit_stands = uint32_t(std::strtoul(word.c_str() + 14, nullptr, 10));
    else if (word.rfind("present_stands=", 0) == 0) c.present_stands = uint32_t(std::strtoul(word.c_str() + 15, nullptr, 10));
    else if (word.rfind("acquire_stands=", 0) == 0) c.acquire_stands = uint32_t(std::strtoul(word.c_str() + 15, nullptr, 10));
    else if (word.rfind("driver=", 0) == 0) c.driver = uint32_t(std::strtoul(word.c_str() + 7, nullptr, 10));
    else if (word == "seen") c.seen = true;
    else if (word.rfind("stands_ms=", 0) == 0) c.stands_ms = uint32_t(std::strtoul(word.c_str() + 10, nullptr, 10));
    else if (word == "screen_off") c.screen_off = true;
    else if (word == "no_watch") c.no_watch = true;
    else if (word == "image_sizes") c.image_sizes = true;
    else if (word == "window_sizes") c.window_sizes = true;
    else if (word == "store") c.store = true;
    else if (word.rfind("store=", 0) == 0) c.store = true, c.write_ms = uint32_t(std::strtoul(word.c_str() + 6, nullptr, 10));
    else if (word == "amd") {
      c.no_d24 = c.one_queue = c.limits = c.image_sizes = true;
      c.driver = VK_DRIVER_ID_AMD_PROPRIETARY;
    } else if (word == "intel") {
      c.no_d24 = c.one_family = c.one_queue = c.no_sparse = c.limits = true;
      c.driver = VK_DRIVER_ID_INTEL_PROPRIETARY_WINDOWS;
    } else if (word == "old") {
      c.one_queue = c.no_sparse = c.no_extensions = c.limits = true;
      c.api = VK_API_VERSION_1_1;
      c.memory = VkDeviceSize(2048) << 20;
    } else {
      if (error) *error = "another card: no such word: " + word;
      return false;
    }
  }
  c.on = true;
  c.real = fn;
  fn.vkGetPhysicalDeviceProperties = get_properties;
  fn.vkGetPhysicalDeviceProperties2 = get_properties_2;
  fn.vkGetPhysicalDeviceFeatures = get_features;
  fn.vkGetPhysicalDeviceFeatures2 = get_features_2;
  fn.vkGetPhysicalDeviceQueueFamilyProperties = get_families;
  fn.vkGetPhysicalDeviceFormatProperties = get_format;
  fn.vkGetPhysicalDeviceImageFormatProperties = get_image_format;
  fn.vkEnumerateDeviceExtensionProperties = get_extensions;
  fn.vkGetPhysicalDeviceMemoryProperties = get_memory;
  fn.vkGetPhysicalDeviceMemoryProperties2 = get_memory_2;
  fn.vkCreateDevice = create_device;
  if (c.broken) fn.vkEnumeratePhysicalDevices = enumerate;
#if defined(BF_VK_WIN32)
  if (c.lost_after) fn.vkCreateWin32SurfaceKHR = make_surface;
#endif
  log(1, "a test: the card answers as another one would (%s)", words.c_str());
  return true;
}

void pretend_device(Functions& fn) {
  if (!g_card.on) return;
  g_card.device = fn;
  fn.vkCreateImage = create_image;
  if (g_card.larger) fn.vkGetImageMemoryRequirements = image_needs;
#if defined(BF_VK_WIN32)
  if (g_card.lost_after && fn.vkQueuePresentKHR) {
    fn.vkAcquireNextImageKHR = acquire;
    fn.vkQueuePresentKHR = present;
  }
#endif
  if (g_card.images && fn.vkAcquireNextImageKHR) {
    fn.vkAcquireNextImageKHR = acquire;
    fn.vkGetFenceStatus = fence_status;
    fn.vkWaitForFences = wait_fences;
    fn.vkDestroyDevice = destroy_device;
  }
  if (g_card.signal_lost && fn.vkSignalSemaphore) fn.vkSignalSemaphore = signal;
  g_card.gone_from = std::chrono::steady_clock::now() + std::chrono::seconds(g_card.bind_gone);
  g_card.full_from = (std::chrono::steady_clock::now() + std::chrono::seconds(g_card.memory_full)).time_since_epoch().count();
  if ((g_card.bind_deaf || g_card.bind_gone) && fn.vkQueueBindSparse) fn.vkQueueBindSparse = bind_sparse;
  if (g_card.submit_stands) g_card.submit = std::exchange(fn.vkQueueSubmit, submit_or_stand);
  if (g_card.present_stands && fn.vkQueuePresentKHR) g_card.present = std::exchange(fn.vkQueuePresentKHR, present_or_stand);
  if (g_card.acquire_stands && fn.vkAcquireNextImageKHR)
    g_card.acquire = std::exchange(fn.vkAcquireNextImageKHR, acquire_or_stand);
  if (g_card.memory) {
    fn.vkAllocateMemory = allocate;
    fn.vkFreeMemory = free_memory;
  }
  if (g_card.store) {
    fn.vkCreateGraphicsPipelines = graphics_pipelines;
    fn.vkCreateComputePipelines = compute_pipelines;
    fn.vkCreatePipelineCache = create_cache;
    fn.vkGetPipelineCacheData = cache_data;
    fn.vkDestroyPipelineCache = destroy_cache;
    fn.vkDestroyPipeline = destroy_pipeline;
    fn.vkCreatePipelineLayout = create_layout;
    fn.vkDestroyPipelineLayout = destroy_layout;
  }
  if (!g_card.limits) return;
  if (!g_card.store) fn.vkCreatePipelineLayout = pipeline_layout;
  fn.vkCreateDescriptorSetLayout = set_layout;
  fn.vkUpdateDescriptorSets = update_sets;
  fn.vkCmdBindDescriptorSets = bind_sets;
  fn.vkFlushMappedMemoryRanges = flush;
}

uint64_t pretend_refused() { return g_card.refused.load(); }
uint64_t pretend_waits() { return g_card.waits.load(); }
uint64_t pretend_images_lost() { return g_card.images_lost.load(); }
void pretend_comes_back() { g_card.come_back = true; }
bool pretend_seen() { return g_card.seen.load(); }
void pretend_seen(bool seen) { g_card.seen = seen; }
bool pretend_screen_off() { return g_card.screen_off.load(); }
void pretend_screen_off(bool off) { g_card.screen_off = off; }
bool pretend_no_watch() { return g_card.no_watch.load(); }
void pretend_images(uint32_t never, uint32_t late_ms, uint32_t late) {
  std::lock_guard<std::mutex> hold(g_card.lock);
  g_card.late_left = late;
  g_card.lose = never;
  g_card.image_late = late_ms;
}

}  // namespace bf::render::backend
