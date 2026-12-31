#pragma once
// Every graphics device the game makes on the same high-performance GPU (King Kong's fix, its commit 371e6771, task
// 203; the selection order is gpu_choice.h): the SDK's provider (our bfnative plugin's Vulkan device, the launcher's
// pages; the Xenos plugin's D3D12 or Vulkan one in developer builds) and NativeXRenderer's own Vulkan device, which
// takes the same vulkan_device (bf/third_party/native-x-renderer/src/device.cpp, D161).

#include <cstdint>
#include <string>

namespace bf1943 {

enum class GpuApi { kVulkan };  // no Direct3D 12: the renderer has none

// Once per process and API, before an SDK provider is made (Bf1943App::OnPreSetup): unless the player set
// vulkan_device (config, command line or environment), point it at the high-performance GPU. The
// value is applied as a command-line value so it is never written to a settings file (adapter numbers change when a
// GPU is added or removed). Logs the choice and the adapter list.
void PreferHighPerformanceGpu(GpuApi api);
// Ours: begins to list the cards on a thread of its own, since the first Vulkan instance of a process takes 0.2 to 0.6 s.
// Whoever needs the list waits for the rest of it.
void ListGpusAhead();

// The GPU the game's Vulkan device is made on (recommended settings, hardware_info.cpp): the device `player_choice`
// names (vulkan_device >= 0), else the high-performance choice above. The devices are listed once per process (this
// and PreferHighPerformanceGpu share the list), so asking costs nothing more at a start. False when Vulkan lists none.
struct VulkanGpu {
  int index = -1;
  std::string name;
  uint32_t vendor_id = 0, device_id = 0;
  uint32_t api_version = 0, driver_version = 0;
  int type = 0;               // VkPhysicalDeviceType: 1 integrated, 2 discrete, 3 virtual, 4 CPU
  uint64_t local_memory = 0;  // the largest device-local heap, bytes
};
bool GameVulkanGpu(int player_choice, VulkanGpu* out);

}  // namespace bf1943
