// A swap chain of DXGI under pictures of Vulkan (dxgi.h).
#include "dxgi.h"

#include "backend.h"
#include "watch.h"

#if !defined(_WIN32)

namespace bf::render::backend {

struct DxgiChain::State {
  std::vector<VkImage> images;
};
bool hdr_on_screen(void*) { return false; }
DxgiChain::DxgiChain() : state_(std::make_unique<State>()) {}
DxgiChain::~DxgiChain() = default;
bool DxgiChain::create(Device&, std::string* error) {
  if (error) *error = "DXGI is a part of Windows";
  return false;
}
const Device* DxgiChain::device() const { return nullptr; }
bool DxgiChain::make(void*, VkExtent2D, uint32_t, VkImageUsageFlags, bool, std::string*) { return false; }
void DxgiChain::end() {}
bool DxgiChain::made() const { return false; }
const std::vector<VkImage>& DxgiChain::images() const { return state_->images; }
int DxgiChain::acquire(uint64_t) { return -1; }
VkResult DxgiChain::present(uint32_t, VkSemaphore) { return VK_ERROR_INITIALIZATION_FAILED; }

}  // namespace bf::render::backend

#else

#include <d3d12.h>
#include <dxgi1_5.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>

namespace bf::render::backend {
namespace {

constexpr UINT kBuffers = 3;           // DXGI's own, beside the images that Vulkan draws into
constexpr DWORD kEndWait = 1000;       // ms, for the last pictures at the end of a swap chain
constexpr DWORD kBufferWait = 2000;    // ms, for a list of three pictures before
constexpr int kTries = 4;              // the swap chain before this one may still be on its way out

template <typename T>
struct Com {
  T* p = nullptr;
  Com() = default;
  Com(const Com&) = delete;
  Com& operator=(const Com&) = delete;
  ~Com() { reset(); }
  void reset() {
    if (p) p->Release();
    p = nullptr;
  }
  T* operator->() const { return p; }
  explicit operator bool() const { return p != nullptr; }
  T** put() {
    reset();
    return &p;
  }
};

bool fail(std::string* error, const char* what, HRESULT code) {
  char text[160];
  std::snprintf(text, sizeof(text), "%s: %08lx", what, static_cast<unsigned long>(code));
  if (error) *error = text;
  return false;
}

template <typename Function>
Function from(const wchar_t* library, const char* name) {
  const HMODULE module = LoadLibraryExW(library, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
  return module ? reinterpret_cast<Function>(reinterpret_cast<void*>(GetProcAddress(module, name))) : nullptr;
}

}  // namespace

bool hdr_on_screen(void* window) {
  MONITORINFOEXW monitor{};
  monitor.cbSize = sizeof(monitor);
  if (!GetMonitorInfoW(MonitorFromWindow(static_cast<HWND>(window), MONITOR_DEFAULTTONEAREST), &monitor)) return false;
  UINT32 path_count = 0, mode_count = 0;
  if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &path_count, &mode_count) != ERROR_SUCCESS) return false;
  std::vector<DISPLAYCONFIG_PATH_INFO> paths(path_count);
  std::vector<DISPLAYCONFIG_MODE_INFO> modes(mode_count);
  if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &path_count, paths.data(), &mode_count, modes.data(), nullptr) != ERROR_SUCCESS)
    return false;
  paths.resize(path_count);
  for (const DISPLAYCONFIG_PATH_INFO& path : paths) {
    DISPLAYCONFIG_SOURCE_DEVICE_NAME name{};
    name.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof(name), path.sourceInfo.adapterId, path.sourceInfo.id};
    if (DisplayConfigGetDeviceInfo(&name.header) != ERROR_SUCCESS || std::wcscmp(name.viewGdiDeviceName, monitor.szDevice)) continue;
    // DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO_2, since Windows 11 24H2: the player's switch, whatever the screen shows now.
    struct {
      DISPLAYCONFIG_DEVICE_INFO_HEADER header;
      UINT32 value, encoding, bits, active;
    } color{};
    color.header = {DISPLAYCONFIG_DEVICE_INFO_TYPE(15), sizeof(color), path.targetInfo.adapterId, path.targetInfo.id};
    if (DisplayConfigGetDeviceInfo(&color.header) == ERROR_SUCCESS) return (color.value & 0x20) != 0;  // highDynamicRangeUserEnabled
    // DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO, since Windows 10 1709.
    color = {};
    color.header = {DISPLAYCONFIG_DEVICE_INFO_TYPE(9), sizeof(color) - sizeof(color.active), path.targetInfo.adapterId, path.targetInfo.id};
    return DisplayConfigGetDeviceInfo(&color.header) == ERROR_SUCCESS && (color.value & 0x2) != 0;  // advancedColorEnabled
  }
  return false;
}

struct DxgiChain::State {
  Device* device = nullptr;
  Com<IDXGIFactory5> factory;
  Com<ID3D12Device> d3d;
  Com<ID3D12CommandQueue> queue;
  Com<ID3D12Fence> fence;
  Com<ID3D12GraphicsCommandList> list;
  HANDLE event = nullptr;
  VkSemaphore turn = VK_NULL_HANDLE;  // the same fence, as Vulkan's timeline: Vulkan gives an image over with one value and
  uint64_t value = 0;                 // gets it back with the next
  bool can_tear = false, torn = false;

  Com<IDXGISwapChain3> chain;
  HWND window = nullptr;
  struct Buffer {  // of DXGI
    Com<ID3D12Resource> resource;
    Com<ID3D12CommandAllocator> allocator;
    uint64_t done = 0;
  };
  std::array<Buffer, kBuffers> buffers;
  struct Picture {  // what Vulkan draws into
    Com<ID3D12Resource> resource;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    uint64_t free_at = 0;
    bool out = false;
  };
  std::vector<std::unique_ptr<Picture>> pictures;
  std::vector<VkImage> images;
  VkCommandPool pool = VK_NULL_HANDLE;
  std::vector<VkCommandBuffer> give;  // for each image: over to Direct3D

  PFN_vkGetMemoryWin32HandlePropertiesKHR handle_properties = nullptr;
  PFN_vkImportSemaphoreWin32HandleKHR import_semaphore = nullptr;

  bool passed(uint64_t point) const { return fence->GetCompletedValue() >= point; }
  bool wait(uint64_t point, DWORD ms) {
    if (passed(point)) return true;
    if (!ms || fence->SetEventOnCompletion(point, event) < 0) return false;
    // An older wait that ran out may signal the event too.
    const ULONGLONG begin = GetTickCount64();
    for (ULONGLONG gone = 0; !passed(point); gone = GetTickCount64() - begin)
      if (gone >= ms || WaitForSingleObject(event, DWORD(ms - gone)) != WAIT_OBJECT_0) return passed(point);
    return true;
  }
  void drain() {
    if (!queue || !fence) return;
    // A lost card never gives an image over: then this program does, so that Direct3D's queue comes to its end.
    if (device->lost()) fence->Signal(value);
    queue->Signal(fence.p, ++value);
    if (!wait(value, kEndWait)) log(1, "DXGI's queue did not come to its end within %lu ms", kEndWait);
  }
  bool make_picture(VkExtent2D size, VkImageUsageFlags usage, std::string* error);
};

DxgiChain::DxgiChain() : state_(std::make_unique<State>()) {}

DxgiChain::~DxgiChain() {
  end();
  State& s = *state_;
  if (s.device && s.turn && !s.device->stuck()) s.device->fn.vkDestroySemaphore(s.device->handle, s.turn, nullptr);
  if (s.event) CloseHandle(s.event);
}

const Device* DxgiChain::device() const { return state_->device; }
bool DxgiChain::made() const { return bool(state_->chain); }
const std::vector<VkImage>& DxgiChain::images() const { return state_->images; }

bool DxgiChain::create(Device& device, std::string* error) {
  State& s = *state_;
  const auto& fn = device.fn;
  const auto refuse = [&](const char* text) {
    if (error) *error = text;
    return false;
  };
  if (!device.features.share_pictures || !device.features.timeline_semaphore) return refuse("the card shares no pictures");
  s.handle_properties = reinterpret_cast<PFN_vkGetMemoryWin32HandlePropertiesKHR>(
      fn.vkGetDeviceProcAddr(device.handle, "vkGetMemoryWin32HandlePropertiesKHR"));
  s.import_semaphore = reinterpret_cast<PFN_vkImportSemaphoreWin32HandleKHR>(
      fn.vkGetDeviceProcAddr(device.handle, "vkImportSemaphoreWin32HandleKHR"));
  if (!s.handle_properties || !s.import_semaphore) return refuse("the driver takes nothing of Direct3D 12");

  VkPhysicalDeviceIDProperties id{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
  VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &id, {}};
  fn.vkGetPhysicalDeviceProperties2(device.physical, &properties);
  if (!id.deviceLUIDValid) return refuse("the card has no name that Direct3D knows");
  LUID luid;
  std::memcpy(&luid, id.deviceLUID, sizeof(luid));

  using MakeFactory = HRESULT(WINAPI*)(UINT, REFIID, void**);
  using MakeDevice = HRESULT(WINAPI*)(IUnknown*, D3D_FEATURE_LEVEL, REFIID, void**);
  const auto make_factory = from<MakeFactory>(L"dxgi.dll", "CreateDXGIFactory2");
  const auto make_device = from<MakeDevice>(L"d3d12.dll", "D3D12CreateDevice");
  if (!make_factory || !make_device) return refuse("no DXGI or Direct3D 12");
  HRESULT made = make_factory(0, IID_PPV_ARGS(s.factory.put()));
  if (made < 0) return fail(error, "CreateDXGIFactory2", made);
  Com<IDXGIAdapter1> adapter;
  made = s.factory->EnumAdapterByLuid(luid, IID_PPV_ARGS(adapter.put()));
  if (made < 0) return fail(error, "EnumAdapterByLuid", made);
  made = make_device(adapter.p, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(s.d3d.put()));
  if (made < 0) return fail(error, "D3D12CreateDevice", made);
  // In front of the game's own work: it is a copy and what DXGI does for Auto HDR, and the next picture waits for it.
  D3D12_COMMAND_QUEUE_DESC queue{};
  queue.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
  queue.Priority = D3D12_COMMAND_QUEUE_PRIORITY_HIGH;
  made = s.d3d->CreateCommandQueue(&queue, IID_PPV_ARGS(s.queue.put()));
  if (made < 0) return fail(error, "CreateCommandQueue", made);
  made = s.d3d->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(s.fence.put()));
  if (made < 0) return fail(error, "CreateFence", made);
  for (State::Buffer& b : s.buffers) {
    made = s.d3d->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(b.allocator.put()));
    if (made < 0) return fail(error, "CreateCommandAllocator", made);
  }
  made = s.d3d->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, s.buffers[0].allocator.p, nullptr, IID_PPV_ARGS(s.list.put()));
  if (made < 0) return fail(error, "CreateCommandList", made);
  s.list->Close();
  BOOL tearing = FALSE;
  s.can_tear = s.factory->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tearing, sizeof(tearing)) >= 0 && tearing;
  s.event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  if (!s.event) return refuse("no event");

  HANDLE shared = nullptr;
  made = s.d3d->CreateSharedHandle(s.fence.p, nullptr, GENERIC_ALL, nullptr, &shared);
  if (made < 0) return fail(error, "CreateSharedHandle of the fence", made);
  VkSemaphoreTypeCreateInfo counts{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
  counts.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
  const VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &counts, 0};
  VkResult r = fn.vkCreateSemaphore(device.handle, &semaphore, nullptr, &s.turn);
  s.device = &device;
  if (r == VK_SUCCESS) {
    VkImportSemaphoreWin32HandleInfoKHR import{VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_WIN32_HANDLE_INFO_KHR};
    import.semaphore = s.turn;
    import.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_D3D12_FENCE_BIT;
    import.handle = shared;
    r = s.import_semaphore(device.handle, &import);
  }
  CloseHandle(shared);  // Vulkan keeps a hold of its own
  return r == VK_SUCCESS || refuse("the driver takes no fence of Direct3D 12");
}

bool DxgiChain::State::make_picture(VkExtent2D size, VkImageUsageFlags usage, std::string* error) {
  const auto& fn = device->fn;
  Picture& p = *pictures.emplace_back(std::make_unique<Picture>());
  images.push_back(VK_NULL_HANDLE);
  const D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT, D3D12_CPU_PAGE_PROPERTY_UNKNOWN, D3D12_MEMORY_POOL_UNKNOWN, 0, 0};
  D3D12_RESOURCE_DESC desc{};
  desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
  desc.Width = size.width;
  desc.Height = size.height;
  desc.DepthOrArraySize = desc.MipLevels = 1;
  desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  desc.SampleDesc.Count = 1;
  // Simultaneous access: in the common state for every queue, with nothing packed in a way that only one side reads.
  desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;
  if (usage & VK_IMAGE_USAGE_STORAGE_BIT) desc.Flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
  HRESULT made = d3d->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_SHARED, &desc, D3D12_RESOURCE_STATE_COMMON, nullptr,
                                              IID_PPV_ARGS(p.resource.put()));
  if (made < 0) return fail(error, "CreateCommittedResource", made);
  struct Shared {
    HANDLE handle = nullptr;
    ~Shared() {
      if (handle) CloseHandle(handle);
    }
  } shared;
  made = d3d->CreateSharedHandle(p.resource.p, nullptr, GENERIC_ALL, nullptr, &shared.handle);
  if (made < 0) return fail(error, "CreateSharedHandle", made);

  VkExternalMemoryImageCreateInfo external{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
  external.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT;
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &external};
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = kFormat;
  info.extent = {size.width, size.height, 1};
  info.mipLevels = info.arrayLayers = 1;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = usage;
  const auto refuse = [&](const char* what, VkResult r) {
    if (error) *error = std::string(what) + ": " + result_name(r);
    return false;
  };
  VkResult r = fn.vkCreateImage(device->handle, &info, nullptr, &images.back());
  if (r != VK_SUCCESS) return refuse("an image of Direct3D's", r);
  VkMemoryWin32HandlePropertiesKHR takes{VK_STRUCTURE_TYPE_MEMORY_WIN32_HANDLE_PROPERTIES_KHR};
  r = handle_properties(device->handle, VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT, shared.handle, &takes);
  if (r != VK_SUCCESS) return refuse("its memory", r);
  VkMemoryRequirements needs{};
  fn.vkGetImageMemoryRequirements(device->handle, images.back(), &needs);
  VkPhysicalDeviceMemoryProperties memory{};
  fn.vkGetPhysicalDeviceMemoryProperties(device->physical, &memory);
  uint32_t type = UINT32_MAX;
  for (uint32_t pass = 0; pass < 2 && type == UINT32_MAX; ++pass)  // of the card first, then any
    for (uint32_t i = 0; i < memory.memoryTypeCount && type == UINT32_MAX; ++i)
      if ((takes.memoryTypeBits & needs.memoryTypeBits & (1u << i)) &&
          (pass || (memory.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)))
        type = i;
  if (type == UINT32_MAX) return refuse("no memory that both take", VK_ERROR_INVALID_EXTERNAL_HANDLE);
  VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
  dedicated.image = images.back();
  VkImportMemoryWin32HandleInfoKHR import{VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR, &dedicated};
  import.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT;
  import.handle = shared.handle;
  const VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &import, needs.size, type};
  r = fn.vkAllocateMemory(device->handle, &allocate, nullptr, &p.memory);
  if (r != VK_SUCCESS) return refuse("its memory in Vulkan", r);
  r = fn.vkBindImageMemory(device->handle, images.back(), p.memory, 0);
  return r == VK_SUCCESS || refuse("the bind of its memory", r);
}

bool DxgiChain::make(void* window, VkExtent2D size, uint32_t count, VkImageUsageFlags usage, bool torn, std::string* error) {
  end();
  State& s = *state_;
  const auto& fn = s.device->fn;
  const auto give_up = [&] {
    end();
    return false;
  };
  // Without it DXGI shows no more pictures than the screen has refreshes.
  if (torn && !s.can_tear) {
    if (error) *error = "this Windows tears no picture";
    return false;
  }
  s.window = static_cast<HWND>(window);
  s.torn = torn;
  DXGI_SWAP_CHAIN_DESC1 desc{};
  desc.Width = size.width;
  desc.Height = size.height;
  desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  desc.SampleDesc.Count = 1;
  desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
  desc.BufferCount = kBuffers;
  desc.Scaling = DXGI_SCALING_STRETCH;
  desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
  desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
  desc.Flags = s.torn ? UINT(DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING) : 0;
  Com<IDXGISwapChain1> first;
  HRESULT made = E_FAIL;
  for (int tries = 0; tries < kTries; ++tries) {
    if (tries) Sleep(20u << tries);
    made = s.factory->CreateSwapChainForHwnd(s.queue.p, s.window, &desc, nullptr, nullptr, first.put());
    if (made != E_ACCESSDENIED) break;  // the window still has another
  }
  if (made < 0) return fail(error, "CreateSwapChainForHwnd", made), give_up();
  // The window's size and Alt with Enter are the game's own affair.
  s.factory->MakeWindowAssociation(s.window, DXGI_MWA_NO_WINDOW_CHANGES | DXGI_MWA_NO_ALT_ENTER);
  made = first->QueryInterface(IID_PPV_ARGS(s.chain.put()));
  if (made < 0) return fail(error, "IDXGISwapChain3", made), give_up();
  for (UINT i = 0; i < kBuffers; ++i) {
    made = s.chain->GetBuffer(i, IID_PPV_ARGS(s.buffers[i].resource.put()));
    if (made < 0) return fail(error, "GetBuffer", made), give_up();
  }
  for (uint32_t i = 0; i < count; ++i)
    if (!s.make_picture(size, usage, error)) return give_up();

  // Each image goes over to Direct3D by a barrier of its own, always the same, on the queue that drew it: on the queue of
  // the presents it cost 3 frames in 100 (docs/r2d/pc.md).
  VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  pool.queueFamilyIndex = s.device->graphics.family;
  VkCommandBufferAllocateInfo buffers{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
  buffers.commandBufferCount = count;
  s.give.assign(count, VK_NULL_HANDLE);
  if (fn.vkCreateCommandPool(s.device->handle, &pool, nullptr, &s.pool) == VK_SUCCESS) {
    buffers.commandPool = s.pool;
    if (fn.vkAllocateCommandBuffers(s.device->handle, &buffers, s.give.data()) != VK_SUCCESS) s.give.clear();
  } else {
    s.give.clear();
  }
  if (s.give.empty()) {
    if (error) *error = "no command buffers";
    return give_up();
  }
  for (uint32_t i = 0; i < count; ++i) {
    const VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    fn.vkBeginCommandBuffer(s.give[i], &begin);
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    barrier.srcQueueFamilyIndex = pool.queueFamilyIndex;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
    barrier.image = s.images[i];
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    fn.vkCmdPipelineBarrier(s.give[i], VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0,
                            nullptr, 1, &barrier);
    fn.vkEndCommandBuffer(s.give[i]);
  }
  return true;
}

void DxgiChain::end() {
  State& s = *state_;
  if (!s.device) return;
  if (s.chain) s.drain();
  if (!s.device->stuck()) {
    const auto& fn = s.device->fn;
    if (s.pool) fn.vkDestroyCommandPool(s.device->handle, s.pool, nullptr);
    for (VkImage image : s.images)
      if (image) fn.vkDestroyImage(s.device->handle, image, nullptr);
    for (const auto& p : s.pictures)
      if (p->memory) fn.vkFreeMemory(s.device->handle, p->memory, nullptr);
  }
  s.pool = VK_NULL_HANDLE;
  s.give.clear();
  s.images.clear();
  s.pictures.clear();
  for (State::Buffer& b : s.buffers) b.resource.reset();
  s.chain.reset();
}

int DxgiChain::acquire(uint64_t timeout_ns) {
  State& s = *state_;
  int best = -1;
  for (size_t i = 0; i < s.pictures.size(); ++i)
    if (!s.pictures[i]->out && (best < 0 || s.pictures[i]->free_at < s.pictures[size_t(best)]->free_at)) best = int(i);
  if (best < 0) return -1;
  const uint64_t ms = std::min<uint64_t>(timeout_ns / 1'000'000 + (timeout_ns % 1'000'000 != 0), 60'000);
  if (!s.wait(s.pictures[size_t(best)]->free_at, DWORD(ms))) return -1;
  s.pictures[size_t(best)]->out = true;
  return best;
}

VkResult DxgiChain::present(uint32_t index, VkSemaphore ready) {
  State& s = *state_;
  if (!s.chain || index >= s.pictures.size()) return VK_ERROR_INITIALIZATION_FAILED;
  State::Picture& picture = *s.pictures[index];
  const uint64_t given = ++s.value;
  Queue::Wait wait;
  wait.semaphore = ready;
  Queue::Submit submit;
  submit.buffers = &s.give[index];
  submit.buffer_count = 1;
  submit.waits = &wait;
  submit.wait_count = 1;
  submit.signals = &s.turn;
  submit.signal_values = &given;
  submit.signal_count = 1;
  VkResult result = VK_SUCCESS;
  if (!s.device->graphics.submit(submit, &result)) return result == VK_SUCCESS ? VK_ERROR_DEVICE_LOST : result;

  const auto failed = [&](const char* what, HRESULT code) {
    log(2, "%s failed: %08lx, the card's own word: %08lx", what, static_cast<unsigned long>(code),
        static_cast<unsigned long>(s.d3d->GetDeviceRemovedReason()));
    return VK_ERROR_UNKNOWN;
  };
  const UINT at = s.chain->GetCurrentBackBufferIndex();
  State::Buffer& buffer = s.buffers[at];
  if (!s.wait(buffer.done, kBufferWait)) return failed("the wait for DXGI's buffer", E_FAIL);
  buffer.allocator->Reset();
  s.list->Reset(buffer.allocator.p, nullptr);
  D3D12_RESOURCE_BARRIER barrier{};
  barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
  barrier.Transition.pResource = buffer.resource.p;
  barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
  barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
  s.list->ResourceBarrier(1, &barrier);
  s.list->CopyResource(buffer.resource.p, picture.resource.p);  // out of the common state by itself, and back
  std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
  s.list->ResourceBarrier(1, &barrier);
  HRESULT code = s.list->Close();
  if (code < 0) return failed("the copy into DXGI's buffer", code);
  s.queue->Wait(s.fence.p, given);
  ID3D12CommandList* const lists[] = {s.list.p};
  s.queue->ExecuteCommandLists(1, lists);
  const uint64_t done = ++s.value;
  s.queue->Signal(s.fence.p, done);
  buffer.done = picture.free_at = done;
  picture.out = false;
  const InDriver in(*s.device, "IDXGISwapChain::Present", 0, s.window);
  code = s.chain->Present(0, s.torn ? DXGI_PRESENT_ALLOW_TEARING : 0);
  return code < 0 ? failed("IDXGISwapChain::Present", code) : VK_SUCCESS;  // a covered window is no fault
}

}  // namespace bf::render::backend

#endif
