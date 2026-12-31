// The high-performance GPU for every device the game makes (gpu_preference.h): King Kong's
// native-renderer/plugin/gpu_preference.cpp (its commit 371e6771), ported as it is. Hybrid laptops (an Intel or AMD
// integrated GPU with an NVIDIA or AMD dedicated one) gave the SDK's provider the first adapter the API lists, the
// integrated GPU, and the game ran there (TekRantGaming, 11 Nov 2026: players' poor performance).

#include "gpu_preference.h"

#include <algorithm>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <vulkan/vulkan.h>
#if !defined(_WIN32)
#include <dlfcn.h>
#endif
#if defined(__APPLE__)
#include <native_x_renderer/native_x_renderer.h>
#endif

#include "gpu_choice.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

// The graphics device choice, the game's own cvars again (as v0.10's SDK had them: -1 automatic). Under SDK v0.11 the
// port bridged them to gpu.vulkan.device / gpu.d3d12.adapter, which only the SDK's Vulkan and D3D12 Xenos drivers
// register: with the game's bfnative driver neither exists, so every read gave 0 ("the player's vulkan_device = 0" on
// a fresh install), the high-performance GPU was never chosen on hybrid laptops, the choice's write was refused, and
// NativeXRenderer forced device 0 (device.cpp, D161) in place of DiligentCore's discrete-first choice.
REXCVAR_DEFINE_INT32(vulkan_device, -1, "GPU", "Vulkan device index (-1 for auto selection)");

namespace bf1943 {
namespace {

using gpu_choice::Candidate;

std::string List(const std::vector<Candidate>& list) {
  std::string out;
  for (const auto& c : list) {
    if (!out.empty()) out += "; ";
    out += std::to_string(c.index) + " " + c.name;
    if (c.software) out += " (software)";
    else if (gpu_choice::IsLayeredName(c.name)) out += " (layered)";
    else if (!c.usable) out += " (no device)";
  }
  return out;
}

// vulkan_device: -1 is automatic; anything else the player (or a test) asked for.
bool PlayerChose(const char* cvar, int* value) {
  *value = rex::cvar::Query<int32_t>(cvar);
  return *value != -1;
}

void Apply(const char* cvar, const char* api_name, const std::vector<Candidate>& list, int chosen) {
  int value = -1;
  if (PlayerChose(cvar, &value)) {
    const Candidate* c = gpu_choice::Find(list, value);
    REXLOG_INFO("BF GPU: {}: the player's {} = {} ({}); adapters: {}", api_name, cvar, value,
                c ? c->name : std::string("not listed"), List(list));
    return;
  }
  const Candidate* c = gpu_choice::Find(list, chosen);
  if (!c) {
    REXLOG_WARN("BF GPU: {}: no suitable adapter found; the renderer chooses. Adapters: {}", api_name, List(list));
    return;
  }
  // The first card is taken anyway: only a different choice needs the cvar (single-GPU PCs keep
  // exactly the old path).
  if (chosen > 0) rex::cvar::SetFlagFromCommandLine(cvar, std::to_string(chosen));
  REXLOG_INFO("BF GPU: {}: {} (index {}, high performance){}; adapters: {}", api_name, c->name, chosen,
              chosen > 0 ? "" : " (the first card)", List(list));
}

// The Vulkan devices as the system's loader lists them, once per process (the GPU choice and the recommended settings
// share the list: one Vulkan instance at a start, as before).
struct VulkanList {
  bool listed = false;  // an instance was made (else the loader or the instance failed: `why`)
  std::string why;
  std::vector<Candidate> candidates;
  std::vector<VulkanGpu> details;  // the same order
};

const VulkanList& ListVulkan() {
  static VulkanList result;
  static std::once_flag once;
  std::call_once(once, [] {
  // The system's Vulkan loader (SDK v0.11+ port: the SDK's instance class is private to its driver), before the
  // window and SDL's video exist: the same device order as the SDK's driver and DiligentCore's instance in
  // NativeXRenderer, both what vkEnumeratePhysicalDevices gives.
#if defined(_WIN32)
  HMODULE loader = LoadLibraryA("vulkan-1.dll");
  auto get = loader ? reinterpret_cast<PFN_vkGetInstanceProcAddr>(GetProcAddress(loader, "vkGetInstanceProcAddr"))
                    : nullptr;
  struct Unload {
    HMODULE m;
    ~Unload() {
      if (m) FreeLibrary(m);
    }
  } unload{loader};
#elif defined(__APPLE__)
  // macOS: the loader beside the program, kept loaded for the renderer (it also names MoltenVK's driver file for it).
  void* loader = native_x_renderer::MacVulkanLoader();
  auto get = loader ? reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(loader, "vkGetInstanceProcAddr")) : nullptr;
#else
  void* loader = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
  auto get = loader ? reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(loader, "vkGetInstanceProcAddr")) : nullptr;
  struct Unload {
    void* m;
    ~Unload() {
      if (m) dlclose(m);
    }
  } unload{loader};
#endif
  auto create = get ? reinterpret_cast<PFN_vkCreateInstance>(get(nullptr, "vkCreateInstance")) : nullptr;
  if (!create) {
    result.why = "the loader has no vkCreateInstance";
    return;
  }
  VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
  app.pApplicationName = "bf1943 GPU choice";
  app.apiVersion = VK_API_VERSION_1_1;
  VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
  info.pApplicationInfo = &app;
#if defined(__APPLE__)
  // MoltenVK is a portability driver: the loader lists it only to an instance that asks for those.
  const char* const portability = VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME;
  info.flags |= VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
  info.enabledExtensionCount = 1;
  info.ppEnabledExtensionNames = &portability;
#endif
  VkInstance instance = VK_NULL_HANDLE;
  if (create(&info, nullptr, &instance) != VK_SUCCESS) {
    result.why = "no Vulkan instance";
    return;
  }
  result.listed = true;
  auto destroy = reinterpret_cast<PFN_vkDestroyInstance>(get(instance, "vkDestroyInstance"));
  auto enumerate = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(get(instance, "vkEnumeratePhysicalDevices"));
  auto properties = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(get(instance, "vkGetPhysicalDeviceProperties"));
  auto memory = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
      get(instance, "vkGetPhysicalDeviceMemoryProperties"));
  std::vector<VkPhysicalDevice> devices;
  uint32_t count = 0;
  if (enumerate && enumerate(instance, &count, nullptr) == VK_SUCCESS && count) {
    devices.resize(count);
    if (enumerate(instance, &count, devices.data()) != VK_SUCCESS) devices.clear();
    devices.resize(std::min<size_t>(devices.size(), count));
  }
  for (size_t i = 0; i < devices.size() && properties && memory; ++i) {
    VkPhysicalDeviceProperties p{};
    properties(devices[i], &p);
    VkPhysicalDeviceMemoryProperties m{};
    memory(devices[i], &m);
    Candidate c;
    c.index = int(i);
    c.name = p.deviceName;
    switch (p.deviceType) {
      case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: c.kind = gpu_choice::Kind::kDiscrete; break;
      case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: c.kind = gpu_choice::Kind::kIntegrated; break;
      case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: c.kind = gpu_choice::Kind::kVirtual; break;
      case VK_PHYSICAL_DEVICE_TYPE_CPU: c.kind = gpu_choice::Kind::kCpu; c.software = true; break;
      default: break;
    }
    for (uint32_t h = 0; h < m.memoryHeapCount; ++h)
      if ((m.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) && m.memoryHeaps[h].size > c.local_memory)
        c.local_memory = m.memoryHeaps[h].size;
    VulkanGpu g;
    g.index = c.index;
    g.name = c.name;
    g.vendor_id = p.vendorID, g.device_id = p.deviceID;
    g.api_version = p.apiVersion, g.driver_version = p.driverVersion;
    g.type = int(p.deviceType);
    g.local_memory = c.local_memory;
    result.candidates.push_back(c);
    result.details.push_back(g);
  }
  if (destroy) destroy(instance, nullptr);
  });
  return result;
}

void ChooseVulkan() {
  const VulkanList& list = ListVulkan();
  if (!list.listed) {
    REXLOG_WARN("BF GPU: Vulkan: {}; the renderer chooses", list.why);
    return;
  }
  Apply("vulkan_device", "Vulkan", list.candidates, gpu_choice::Choose(list.candidates));
}

}  // namespace

bool GameVulkanGpu(int player_choice, VulkanGpu* out) {
  const VulkanList& list = ListVulkan();
  const int index = player_choice >= 0 ? player_choice : gpu_choice::Choose(list.candidates);
  // A player's device that is not listed: the SDK and the renderer start on device 0 then (device.cpp, D161).
  for (const VulkanGpu& g : list.details)
    if (g.index == index || (player_choice >= 0 && index >= int(list.details.size()) && g.index == 0)) {
      *out = g;
      return true;
    }
  return false;
}

void ListGpusAhead() {
  std::thread([] { ListVulkan(); }).detach();
}

void PreferHighPerformanceGpu(GpuApi api) {
  static std::once_flag vulkan_once;
  if (api == GpuApi::kVulkan) std::call_once(vulkan_once, ChooseVulkan);
}

}  // namespace bf1943
