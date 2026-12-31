// A card of AMD that is not there: a library that stands in front of Linux's Vulkan loader, for any program of ours.
//
// Mesa's driver for AMD plays each of AMD's chips without one (RADV_FORCE_FAMILY=VANGOGH is the Steam Deck's). It says
// what the chip can do and compiles our shaders for it. That is all: it has no memory, and it falls at a program's first
// image and its first command buffer. This library stands for the rest: memory, images that are only a number, commands
// that do nothing and are done at once. It also asks the driver for each pipeline what its shaders need of the chip and
// writes that down:
//
//   BF_NO_CARD=<file>       a line a stage: "stage", the pipeline, the stage, then name=value for each of the driver's
//                           numbers, with words=<a number of the stage's SPIR-V> in front, the same as the layer that
//                           counts gives it; and "name", the pipeline, its name, for those that get one
//   BF_NO_CARD_TEXT=<dir>   the machine code of each stage as well, a file each
//   BF_NO_CARD_MEMORY=<MB>  the card's memory, 8192 unless it is given
//
// clang++ -shared -fPIC -o libvulkan.so.1 no_card.cpp -ldl; then LD_LIBRARY_PATH names its folder (amd.py does it all).
// The program takes every function through vkGetInstanceProcAddr (backend/instance.cpp), so that one is all there is here.
#include <vulkan/vulkan.h>

#include <dlfcn.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace {

PFN_vkGetInstanceProcAddr g_next = nullptr;
VkInstance g_instance = VK_NULL_HANDLE;
VkDevice g_device = VK_NULL_HANDLE;  // the program's one device
PFN_vkGetDeviceProcAddr g_next_device = nullptr;
std::mutex g_lock;
std::FILE* g_out = nullptr;
constexpr uint32_t kTypes = 4;

template <typename F>
F instance_function(const char* name) {
  return reinterpret_cast<F>(g_next(g_instance, name));
}
template <typename F>
F device_function(VkDevice device, const char* name) {
  return reinterpret_cast<F>(g_next_device(device, name));
}

void add_memory(VkPhysicalDeviceMemoryProperties& m) {
  if (m.memoryTypeCount) return;
  const char* asked = std::getenv("BF_NO_CARD_MEMORY");
  m.memoryHeapCount = 2;
  m.memoryHeaps[0] = {VkDeviceSize(asked ? std::strtoull(asked, nullptr, 10) : 8192) << 20, VK_MEMORY_HEAP_DEVICE_LOCAL_BIT};
  m.memoryHeaps[1] = {VkDeviceSize(16) << 30, 0};
  constexpr VkMemoryPropertyFlags kSeen = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
  m.memoryTypeCount = kTypes;  // in the order in which AMD's drivers give them
  m.memoryTypes[0] = {VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0};
  m.memoryTypes[1] = {kSeen, 1};
  m.memoryTypes[2] = {VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | kSeen, 0};
  m.memoryTypes[3] = {kSeen | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, 1};
}

void VKAPI_CALL get_memory(VkPhysicalDevice device, VkPhysicalDeviceMemoryProperties* out) {
  instance_function<PFN_vkGetPhysicalDeviceMemoryProperties>("vkGetPhysicalDeviceMemoryProperties")(device, out);
  add_memory(*out);
}
// (The driver falls when it is asked for what is left of a memory that is not there, so it is not asked.)
void VKAPI_CALL get_memory_2(VkPhysicalDevice device, VkPhysicalDeviceMemoryProperties2* out) {
  get_memory(device, &out->memoryProperties);
  for (auto* s = static_cast<VkBaseOutStructure*>(out->pNext); s; s = s->pNext) {
    if (s->sType != VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT) continue;
    auto* budget = reinterpret_cast<VkPhysicalDeviceMemoryBudgetPropertiesEXT*>(s);
    for (uint32_t h = 0; h < 2; ++h) budget->heapBudget[h] = out->memoryProperties.memoryHeaps[h].size, budget->heapUsage[h] = 0;
  }
}
void any_type(VkMemoryRequirements& r) {
  if (!r.memoryTypeBits) r.memoryTypeBits = (1u << kTypes) - 1;
}
void VKAPI_CALL buffer_needs(VkDevice device, VkBuffer buffer, VkMemoryRequirements* out) {
  device_function<PFN_vkGetBufferMemoryRequirements>(device, "vkGetBufferMemoryRequirements")(device, buffer, out);
  any_type(*out);
}

// Images: a number for each, and how much memory it would take.
std::map<uint64_t, VkDeviceSize> g_images;
uint64_t g_last = 0;

template <typename T>
T new_handle() {
  return reinterpret_cast<T>(++g_last);
}
VkDeviceSize image_bytes(const VkImageCreateInfo& i) {
  VkDeviceSize texel = 4, texels = VkDeviceSize(i.extent.width) * i.extent.height * i.extent.depth * i.arrayLayers * i.samples;
  if (i.format >= VK_FORMAT_BC1_RGB_UNORM_BLOCK && i.format <= VK_FORMAT_BC7_SRGB_BLOCK) texel = 1;
  else if (i.format < VK_FORMAT_R8G8B8A8_UNORM && i.format >= VK_FORMAT_R8_UNORM) texel = 2;
  else if (i.format >= VK_FORMAT_R16G16B16A16_UNORM && i.format <= VK_FORMAT_R16G16B16A16_SFLOAT) texel = 8;
  else if (i.format >= VK_FORMAT_R32G32B32A32_UINT && i.format <= VK_FORMAT_R32G32B32A32_SFLOAT) texel = 16;
  return (texels * texel * (i.mipLevels > 1 ? 4 : 3) / 3 + 65535) & ~VkDeviceSize(65535);
}
VkResult VKAPI_CALL create_image(VkDevice, const VkImageCreateInfo* info, const VkAllocationCallbacks*, VkImage* out) {
  std::lock_guard<std::mutex> hold(g_lock);
  *out = new_handle<VkImage>();
  g_images[uint64_t(*out)] = image_bytes(*info);
  return VK_SUCCESS;
}
void VKAPI_CALL destroy_image(VkDevice, VkImage image, const VkAllocationCallbacks*) {
  std::lock_guard<std::mutex> hold(g_lock);
  g_images.erase(uint64_t(image));
}
void VKAPI_CALL image_needs(VkDevice, VkImage image, VkMemoryRequirements* out) {
  std::lock_guard<std::mutex> hold(g_lock);
  *out = {g_images[uint64_t(image)], 65536, (1u << kTypes) - 1};
}
VkResult VKAPI_CALL bind_image(VkDevice, VkImage, VkDeviceMemory, VkDeviceSize) { return VK_SUCCESS; }
VkResult VKAPI_CALL create_view(VkDevice, const VkImageViewCreateInfo*, const VkAllocationCallbacks*, VkImageView* out) {
  std::lock_guard<std::mutex> hold(g_lock);
  *out = new_handle<VkImageView>();
  return VK_SUCCESS;
}
void VKAPI_CALL destroy_view(VkDevice, VkImageView, const VkAllocationCallbacks*) {}
void VKAPI_CALL write_sets(VkDevice, uint32_t, const VkWriteDescriptorSet*, uint32_t, const VkCopyDescriptorSet*) {}
void VKAPI_CALL write_set_by(VkDevice, VkDescriptorSet, VkDescriptorUpdateTemplate, const void*) {}
VkResult VKAPI_CALL create_framebuffer(VkDevice, const VkFramebufferCreateInfo*, const VkAllocationCallbacks*, VkFramebuffer* out) {
  std::lock_guard<std::mutex> hold(g_lock);
  *out = new_handle<VkFramebuffer>();
  return VK_SUCCESS;
}
void VKAPI_CALL destroy_framebuffer(VkDevice, VkFramebuffer, const VkAllocationCallbacks*) {}

VkResult VKAPI_CALL create_instance(const VkInstanceCreateInfo* info, const VkAllocationCallbacks* callbacks, VkInstance* out) {
  const VkResult result = reinterpret_cast<PFN_vkCreateInstance>(g_next(VK_NULL_HANDLE, "vkCreateInstance"))(info, callbacks, out);
  if (result == VK_SUCCESS) {
    g_instance = *out;
    g_next_device = instance_function<PFN_vkGetDeviceProcAddr>("vkGetDeviceProcAddr");
  }
  return result;
}

VkResult VKAPI_CALL create_device(VkPhysicalDevice card, const VkDeviceCreateInfo* info, const VkAllocationCallbacks* callbacks,
                                  VkDevice* out) {
  VkDeviceCreateInfo more = *info;
  std::vector<const char*> names(info->ppEnabledExtensionNames, info->ppEnabledExtensionNames + info->enabledExtensionCount);
  names.push_back(VK_KHR_PIPELINE_EXECUTABLE_PROPERTIES_EXTENSION_NAME);
  more.enabledExtensionCount = uint32_t(names.size());
  more.ppEnabledExtensionNames = names.data();
  VkPhysicalDevicePipelineExecutablePropertiesFeaturesKHR wish{
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_EXECUTABLE_PROPERTIES_FEATURES_KHR};
  wish.pipelineExecutableInfo = VK_TRUE;
  wish.pNext = const_cast<void*>(more.pNext);
  more.pNext = &wish;
  const VkResult result = instance_function<PFN_vkCreateDevice>("vkCreateDevice")(card, &more, callbacks, out);
  if (result == VK_SUCCESS) g_device = *out;
  return result;
}

// Which shader it is: the same words have the same number in every program.
uint64_t number_of(const VkShaderModuleCreateInfo& info) {
  uint64_t number = 1469598103934665603ull;
  for (size_t i = 0; i < info.codeSize / 4; ++i) number = (number ^ info.pCode[i]) * 1099511628211ull;
  return number;
}
std::map<VkShaderModule, uint64_t> g_modules;  // under the lock
VkResult VKAPI_CALL create_module(VkDevice device, const VkShaderModuleCreateInfo* info,
                                  const VkAllocationCallbacks* callbacks, VkShaderModule* out) {
  static const auto make = device_function<PFN_vkCreateShaderModule>(device, "vkCreateShaderModule");
  const VkResult result = make(device, info, callbacks, out);
  if (result == VK_SUCCESS && g_out) {
    std::lock_guard<std::mutex> hold(g_lock);
    g_modules[*out] = number_of(*info);
  }
  return result;
}
template <typename T>
const T* linked(const void* chain, VkStructureType type) {
  for (auto* s = static_cast<const VkBaseInStructure*>(chain); s; s = s->pNext)
    if (s->sType == type) return reinterpret_cast<const T*>(s);
  return nullptr;
}
using Numbers = std::map<std::string, uint64_t>;  // of a pipeline's stages, by the driver's name for a stage
void add_number(Numbers& numbers, const VkPipelineShaderStageCreateInfo& stage) {
  const auto* words = linked<VkShaderModuleCreateInfo>(stage.pNext, VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO);
  const char* const name = stage.stage == VK_SHADER_STAGE_VERTEX_BIT     ? "vertex"
                           : stage.stage == VK_SHADER_STAGE_FRAGMENT_BIT ? "fragment"
                                                                         : "compute";
  std::lock_guard<std::mutex> hold(g_lock);
  numbers[name] = stage.module ? g_modules[stage.module] : words ? number_of(*words) : 0;
}
Numbers numbers_of(const VkGraphicsPipelineCreateInfo& info) {
  Numbers numbers;
  for (uint32_t i = 0; i < info.stageCount; ++i) add_number(numbers, info.pStages[i]);
  return numbers;
}
Numbers numbers_of(const VkComputePipelineCreateInfo& info) {
  Numbers numbers;
  add_number(numbers, info.stage);
  return numbers;
}

// What the driver says of each stage of a pipeline that was just made.
void write_down(VkDevice device, VkPipeline pipeline, const Numbers& words) {
  if (!g_out || !pipeline) return;
  VkPipelineInfoKHR of{VK_STRUCTURE_TYPE_PIPELINE_INFO_KHR, nullptr, pipeline};
  const auto parts = device_function<PFN_vkGetPipelineExecutablePropertiesKHR>(device, "vkGetPipelineExecutablePropertiesKHR");
  const auto numbers = device_function<PFN_vkGetPipelineExecutableStatisticsKHR>(device, "vkGetPipelineExecutableStatisticsKHR");
  const auto texts = device_function<PFN_vkGetPipelineExecutableInternalRepresentationsKHR>(
      device, "vkGetPipelineExecutableInternalRepresentationsKHR");
  uint32_t count = 0;
  if (!parts || !numbers || parts(device, &of, &count, nullptr) != VK_SUCCESS) return;
  std::vector<VkPipelineExecutablePropertiesKHR> all(count, {VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_PROPERTIES_KHR});
  parts(device, &of, &count, all.data());
  static const char* const folder = std::getenv("BF_NO_CARD_TEXT");
  for (uint32_t i = 0; i < count; ++i) {
    VkPipelineExecutableInfoKHR one{VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INFO_KHR, nullptr, pipeline, i};
    uint32_t n = 0;
    numbers(device, &one, &n, nullptr);
    std::vector<VkPipelineExecutableStatisticKHR> values(n, {VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_STATISTIC_KHR});
    numbers(device, &one, &n, values.data());
    char which[40] = "";
    if (const auto it = words.find(all[i].name); it != words.end())
      std::snprintf(which, sizeof(which), "\twords=%llu", (unsigned long long)it->second);
    std::string line = "stage\t" + std::to_string(uint64_t(pipeline)) + "\t" + all[i].name + which + "\tsubgroup=" +
                       std::to_string(all[i].subgroupSize);
    for (const VkPipelineExecutableStatisticKHR& v : values) {
      char text[64];
      if (v.format == VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_FLOAT64_KHR) std::snprintf(text, sizeof(text), "%g", v.value.f64);
      else std::snprintf(text, sizeof(text), "%llu", (unsigned long long)v.value.u64);
      line += std::string("\t") + v.name + "=" + text;
    }
    std::lock_guard<std::mutex> hold(g_lock);
    std::fprintf(g_out, "%s\n", line.c_str());
    if (!folder || !texts) continue;
    uint32_t kinds = 0;
    texts(device, &one, &kinds, nullptr);
    std::vector<VkPipelineExecutableInternalRepresentationKHR> forms(
        kinds, {VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INTERNAL_REPRESENTATION_KHR});
    texts(device, &one, &kinds, forms.data());
    std::vector<std::vector<char>> held(kinds);
    for (uint32_t k = 0; k < kinds; ++k) held[k].resize(forms[k].dataSize), forms[k].pData = held[k].data();
    texts(device, &one, &kinds, forms.data());
    for (uint32_t k = 0; k < kinds; ++k) {
      if (!forms[k].isText || held[k].empty()) continue;
      const std::string path = std::string(folder) + "/" + std::to_string(uint64_t(pipeline)) + "_" + std::to_string(i) + "_" +
                               std::to_string(k) + ".txt";
      if (std::FILE* file = std::fopen(path.c_str(), "wb")) {
        std::fprintf(file, "%s: %s\n", all[i].name, forms[k].name);
        std::fwrite(held[k].data(), 1, std::strlen(held[k].data()), file);
        std::fclose(file);
      }
    }
  }
  std::lock_guard<std::mutex> hold(g_lock);
  std::fflush(g_out);
}

constexpr VkPipelineCreateFlags kTell =
    VK_PIPELINE_CREATE_CAPTURE_STATISTICS_BIT_KHR | VK_PIPELINE_CREATE_CAPTURE_INTERNAL_REPRESENTATIONS_BIT_KHR;

template <typename Info, typename Make>
VkResult make_pipelines(Make make, VkDevice device, VkPipelineCache cache, uint32_t count, const Info* infos,
                        const VkAllocationCallbacks* callbacks, VkPipeline* out) {
  std::vector<Info> more(infos, infos + count);
  for (Info& i : more) i.flags |= g_out ? (std::getenv("BF_NO_CARD_TEXT") ? kTell : VK_PIPELINE_CREATE_CAPTURE_STATISTICS_BIT_KHR) : 0;
  const VkResult result = make(device, cache, count, more.data(), callbacks, out);
  for (uint32_t i = 0; i < count && g_out; ++i) write_down(device, out[i], numbers_of(infos[i]));
  return result;
}
VkResult VKAPI_CALL graphics(VkDevice device, VkPipelineCache cache, uint32_t count, const VkGraphicsPipelineCreateInfo* infos,
                             const VkAllocationCallbacks* callbacks, VkPipeline* out) {
  static const auto make = device_function<PFN_vkCreateGraphicsPipelines>(device, "vkCreateGraphicsPipelines");
  return make_pipelines(make, device, cache, count, infos, callbacks, out);
}
VkResult VKAPI_CALL compute(VkDevice device, VkPipelineCache cache, uint32_t count, const VkComputePipelineCreateInfo* infos,
                            const VkAllocationCallbacks* callbacks, VkPipeline* out) {
  static const auto make = device_function<PFN_vkCreateComputePipelines>(device, "vkCreateComputePipelines");
  return make_pipelines(make, device, cache, count, infos, callbacks, out);
}
VkResult VKAPI_CALL named(VkDevice, const VkDebugUtilsObjectNameInfoEXT* info) {
  if (g_out && info->objectType == VK_OBJECT_TYPE_PIPELINE && info->pObjectName) {
    std::lock_guard<std::mutex> hold(g_lock);
    std::fprintf(g_out, "name\t%llu\t%s\n", (unsigned long long)info->objectHandle, info->pObjectName);
    std::fflush(g_out);
  }
  return VK_SUCCESS;
}

// Time. Nothing is ever at work, and the driver has neither a wait nor a timeline semaphore for a card that is not
// there. So a timeline is a number here, each submit is done when it is made, and every query says 0.
std::map<VkSemaphore, uint64_t> g_times;

void reached(uint32_t count, const VkSemaphore* semaphores, const void* chain) {
  const auto* values = linked<VkTimelineSemaphoreSubmitInfo>(chain, VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO);
  std::lock_guard<std::mutex> hold(g_lock);
  for (uint32_t i = 0; values && i < count && i < values->signalSemaphoreValueCount; ++i)
    if (const auto it = g_times.find(semaphores[i]); it != g_times.end()) it->second = values->pSignalSemaphoreValues[i];
}
VkResult VKAPI_CALL create_semaphore(VkDevice device, const VkSemaphoreCreateInfo* info, const VkAllocationCallbacks* callbacks,
                                     VkSemaphore* out) {
  const auto* type = linked<VkSemaphoreTypeCreateInfo>(info->pNext, VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO);
  const bool timeline = type && type->semaphoreType == VK_SEMAPHORE_TYPE_TIMELINE;
  const VkSemaphoreCreateInfo plain{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
  const VkResult result =
      device_function<PFN_vkCreateSemaphore>(device, "vkCreateSemaphore")(device, timeline ? &plain : info, callbacks, out);
  std::lock_guard<std::mutex> hold(g_lock);
  if (result == VK_SUCCESS && timeline) g_times[*out] = type->initialValue;
  return result;
}
void VKAPI_CALL destroy_semaphore(VkDevice device, VkSemaphore semaphore, const VkAllocationCallbacks* callbacks) {
  {
    std::lock_guard<std::mutex> hold(g_lock);
    g_times.erase(semaphore);
  }
  device_function<PFN_vkDestroySemaphore>(device, "vkDestroySemaphore")(device, semaphore, callbacks);
}
VkResult VKAPI_CALL semaphore_value(VkDevice, VkSemaphore semaphore, uint64_t* value) {
  std::lock_guard<std::mutex> hold(g_lock);
  const auto it = g_times.find(semaphore);
  *value = it == g_times.end() ? 0 : it->second;
  return VK_SUCCESS;
}
VkResult VKAPI_CALL signal_semaphore(VkDevice, const VkSemaphoreSignalInfo* info) {
  std::lock_guard<std::mutex> hold(g_lock);
  g_times[info->semaphore] = info->value;
  return VK_SUCCESS;
}
VkResult VKAPI_CALL wait_semaphores(VkDevice, const VkSemaphoreWaitInfo*, uint64_t) { return VK_SUCCESS; }
VkResult VKAPI_CALL submit(VkQueue, uint32_t count, const VkSubmitInfo* infos, VkFence) {
  for (uint32_t i = 0; i < count; ++i) reached(infos[i].signalSemaphoreCount, infos[i].pSignalSemaphores, infos[i].pNext);
  return VK_SUCCESS;
}
VkResult VKAPI_CALL bind_sparse(VkQueue, uint32_t count, const VkBindSparseInfo* infos, VkFence) {
  for (uint32_t i = 0; i < count; ++i) reached(infos[i].signalSemaphoreCount, infos[i].pSignalSemaphores, infos[i].pNext);
  return VK_SUCCESS;
}
VkResult VKAPI_CALL idle_device(VkDevice) { return VK_SUCCESS; }
VkResult VKAPI_CALL idle_queue(VkQueue) { return VK_SUCCESS; }
VkResult VKAPI_CALL begin_commands(VkCommandBuffer, const VkCommandBufferBeginInfo*) { return VK_SUCCESS; }
VkResult VKAPI_CALL end_commands(VkCommandBuffer) { return VK_SUCCESS; }
VkResult VKAPI_CALL reset_commands(VkCommandBuffer, VkCommandBufferResetFlags) { return VK_SUCCESS; }
VkResult VKAPI_CALL reset_pool(VkDevice, VkCommandPool, VkCommandPoolResetFlags) { return VK_SUCCESS; }
VkResult VKAPI_CALL wait_fences(VkDevice, uint32_t, const VkFence*, VkBool32, uint64_t) { return VK_SUCCESS; }
VkResult VKAPI_CALL fence_done(VkDevice, VkFence) { return VK_SUCCESS; }
void VKAPI_CALL no_command() {}  // for every vkCmd: what a caller hands over lies in its own registers and on its own stack
VkResult VKAPI_CALL query_results(VkDevice, VkQueryPool, uint32_t, uint32_t, size_t bytes, void* out, VkDeviceSize,
                                  VkQueryResultFlags) {
  std::memset(out, 0, bytes);
  return VK_SUCCESS;
}

PFN_vkVoidFunction VKAPI_CALL device_entry(VkDevice device, const char* name);

struct Own {
  const char* name;
  PFN_vkVoidFunction function;
};
#define OWN(vk, own) {#vk, reinterpret_cast<PFN_vkVoidFunction>(static_cast<PFN_##vk>(own))}
const Own kInstance[] = {OWN(vkCreateInstance, create_instance),
                         OWN(vkGetPhysicalDeviceMemoryProperties, get_memory),
                         OWN(vkGetPhysicalDeviceMemoryProperties2, get_memory_2),
                         OWN(vkCreateDevice, create_device),
                         OWN(vkGetDeviceProcAddr, device_entry)};
const Own kDevice[] = {OWN(vkGetBufferMemoryRequirements, buffer_needs), OWN(vkGetImageMemoryRequirements, image_needs),
                       OWN(vkCreateShaderModule, create_module), OWN(vkCreateGraphicsPipelines, graphics),
                       OWN(vkCreateComputePipelines, compute),
                       OWN(vkSetDebugUtilsObjectNameEXT, named), OWN(vkGetDeviceProcAddr, device_entry),
                       OWN(vkDeviceWaitIdle, idle_device), OWN(vkQueueWaitIdle, idle_queue),
                       OWN(vkCreateSemaphore, create_semaphore), OWN(vkDestroySemaphore, destroy_semaphore),
                       OWN(vkGetSemaphoreCounterValue, semaphore_value), OWN(vkSignalSemaphore, signal_semaphore),
                       OWN(vkWaitSemaphores, wait_semaphores), OWN(vkQueueSubmit, submit),
                       OWN(vkQueueBindSparse, bind_sparse), OWN(vkGetQueryPoolResults, query_results),
                       OWN(vkBeginCommandBuffer, begin_commands), OWN(vkEndCommandBuffer, end_commands),
                       OWN(vkResetCommandBuffer, reset_commands), OWN(vkResetCommandPool, reset_pool),
                       OWN(vkWaitForFences, wait_fences), OWN(vkGetFenceStatus, fence_done),
                       OWN(vkCreateImage, create_image), OWN(vkDestroyImage, destroy_image),
                       OWN(vkBindImageMemory, bind_image), OWN(vkCreateImageView, create_view),
                       OWN(vkDestroyImageView, destroy_view), OWN(vkUpdateDescriptorSets, write_sets),
                       OWN(vkUpdateDescriptorSetWithTemplate, write_set_by),
                       OWN(vkCreateFramebuffer, create_framebuffer), OWN(vkDestroyFramebuffer, destroy_framebuffer)};
#undef OWN

PFN_vkVoidFunction VKAPI_CALL device_entry(VkDevice device, const char* name) {
  for (const Own& own : kDevice)
    if (!std::strcmp(own.name, name)) return own.function;
  const PFN_vkVoidFunction found = g_next_device(device, name);
  return found && !std::strncmp(name, "vkCmd", 5) ? reinterpret_cast<PFN_vkVoidFunction>(no_command) : found;
}

}  // namespace

extern "C" __attribute__((visibility("default"))) PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance instance,
                                                                                                      const char* name) {
  if (!g_next) {
    void* real = dlopen("/usr/lib/x86_64-linux-gnu/libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!real) return nullptr;
    g_next = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(real, "vkGetInstanceProcAddr"));
    if (const char* path = std::getenv("BF_NO_CARD")) g_out = std::fopen(path, "ab");
  }
  if (!name) return nullptr;
  for (const Own& own : kInstance)
    if (!std::strcmp(own.name, name)) return own.function;
  for (const Own& own : kDevice)
    if (!std::strcmp(own.name, name)) return own.function;
  return g_next(instance, name);
}
