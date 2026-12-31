// The swap chain on the window surface and its rebuild on a resize (task T-0153).
#include "backend.h"
#include "watch.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <thread>

#if defined(_WIN32) && !defined(CREATE_WAITABLE_TIMER_HIGH_RESOLUTION)
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

namespace bf::render::backend {

namespace {

constexpr std::chrono::seconds kNobodyGaveUp{6};  // image_fence: longer than anybody's patience
constexpr std::chrono::milliseconds kOneLook{100};  // two looks count as no more: the clock goes on while the PC sleeps

// A fifth of a millisecond asleep. False where that cannot be had: before Windows 10, version 1803, a sleep takes up to
// 16 ms.
bool doze() {
  constexpr std::chrono::microseconds kDoze{200};
#if defined(_WIN32)
  struct Timer {
    HANDLE handle = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    ~Timer() {
      if (handle) CloseHandle(handle);
    }
  };
  static thread_local Timer timer;
  LARGE_INTEGER due;
  due.QuadPart = -kDoze.count() * 10;
  return timer.handle && SetWaitableTimer(timer.handle, &due, 0, nullptr, nullptr, FALSE) &&
         WaitForSingleObject(timer.handle, INFINITE) == WAIT_OBJECT_0;
#else
  std::this_thread::sleep_for(kDoze);
  return true;
#endif
}

double ms_since(std::chrono::steady_clock::time_point t) {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
}

// Asks for the next image until there is one or the time is over. While the screen holds them all NVIDIA's driver keeps a
// processor at work for its wait, 2 to 3.5 ms of every frame where the pictures come as fast as the screen shows them
// (NativeXRenderer's D99). So the image is asked for without a wait, and the wait is ours, asleep.
template <typename Ask>
VkResult wait_asleep(const Ask& ask, uint64_t timeout_ns) {
  using Clock = std::chrono::steady_clock;
  VkResult r = ask(0);
  const Clock::time_point begin = Clock::now();
  for (uint64_t passed = 0; (r == VK_NOT_READY || r == VK_TIMEOUT) && passed < timeout_ns;
       passed = uint64_t(std::chrono::nanoseconds(Clock::now() - begin).count())) {
    r = ask(doze() ? 0 : timeout_ns - passed);
  }
  return r;
}

// A caller that takes the text says it itself: one that tries again and again would fill the log.
bool fail(std::string* error, const std::string& text) {
  if (error) *error = text;
  else log(2, "%s", text.c_str());
  return false;
}

// The present mode may hold a call back for as long as nobody sees the window: a Wayland desktop does (docs/r2d/platform.md,
// "A stop for good").
bool waits_for_screen(VkPresentModeKHR mode) {
#if defined(_WIN32)
  (void)mode;
  return false;
#else
  return mode == VK_PRESENT_MODE_FIFO_KHR || mode == VK_PRESENT_MODE_FIFO_RELAXED_KHR;
#endif
}

// A fault of DXGI's way may come back with every swap chain, so there is no second try.
std::atomic<bool> g_dxgi_refused{false};
void refuse_dxgi(const char* why) {
  g_dxgi_refused = true;
  log(1, "the pictures do not go through DXGI by our own way (%s): the driver shows them, without Windows' Auto HDR where V-Sync is off", why);
}

void* window_of(const Surface& surface) {
  return surface.window.kind == WindowKind::kWin32 ? surface.window.window : nullptr;
}

}  // namespace

bool Swapchain::dxgi_refused() { return g_dxgi_refused; }

bool Swapchain::create(Device& device, Surface& surface, const SwapchainConfig& config, uint32_t width,
                       uint32_t height, std::string* error) {
  destroy(true);
  if (dxgi_ && dxgi_->device() != &device) dxgi_.reset();
  device_ = &device;
  surface_ = &surface;
  config_ = config;
  if (!device.features.swapchain) return fail(error, "the device was made without a surface (no VK_KHR_swapchain)");
  return make(width, height, error);
}

bool Swapchain::rebuild(uint32_t width, uint32_t height, std::string* error) {
  if (!device_) return fail(error, "rebuild of a swap chain that was never made");
  // Every use of the old images ends first: the present engine's too, which vkDeviceWaitIdle covers.
  const auto asked = std::chrono::steady_clock::now();
  device_->wait_idle();
  took.idle = ms_since(asked);
  return make(width, height, error);
}

void Swapchain::release_images() {
  for (VkImageView v : views) device_->fn.vkDestroyImageView(device_->handle, v, nullptr);
  views.clear();
  images.clear();
}

bool Swapchain::drop(std::string* error, const char* text) {
  release_images();
  release_semaphores();
  device_->fn.vkDestroySwapchainKHR(device_->handle, handle, nullptr);
  handle = VK_NULL_HANDLE;
  return fail(error, text);
}

void Swapchain::release_semaphores() {
  const std::lock_guard<std::mutex> hold(arrivals_);
  for (AcquireSlot& a : acquire_) {
    if (a.semaphore) device_->fn.vkDestroySemaphore(device_->handle, a.semaphore, nullptr);
    if (a.fence) device_->fn.vkDestroyFence(device_->handle, a.fence, nullptr);
  }
  for (const std::vector<VkSemaphore>* all : {&ready_, &handed_over_})
    for (VkSemaphore s : *all)
      if (s) device_->fn.vkDestroySemaphore(device_->handle, s, nullptr);
  acquire_.clear();
  ready_.clear();
  handed_over_.clear();
  next_acquire_ = 0;
}

bool Swapchain::make_views(std::string* error) {
  const Functions& fn = device_->fn;
  for (VkImage image : images) {
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.image = image;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = format;
    view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkImageView v = VK_NULL_HANDLE;
    if (fn.vkCreateImageView(device_->handle, &view, nullptr, &v) != VK_SUCCESS)
      return drop(error, "no view of a swap chain image");
    views.push_back(v);
  }
  return true;
}

// DXGI's way (dxgi.h), or false: then the driver's is made.
bool Swapchain::make_by_dxgi(VkExtent2D size) {
  if (dxgi_refused() || surface_->window.kind != WindowKind::kWin32) return false;
  const auto asked = std::chrono::steady_clock::now();
  std::string why;
  if (!dxgi_) {
    dxgi_ = std::make_unique<DxgiChain>();
    if (!dxgi_->create(*device_, &why)) {
      dxgi_.reset();
      refuse_dxgi(why.c_str());
      return false;
    }
  }
  const bool torn = config_.mode == VK_PRESENT_MODE_IMMEDIATE_KHR;
  if (!dxgi_->make(window_of(*surface_), size, config_.images, config_.usage, torn, &why)) {
    refuse_dxgi(why.c_str());
    return false;
  }
  images = dxgi_->images();
  format = DxgiChain::kFormat;
  color_space = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
  mode = config_.mode;
  extent = size;
  usage = config_.usage;
  bool whole = make_views(&why);
  const VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
  ready_.assign(images.size(), VK_NULL_HANDLE);
  for (VkSemaphore& s : ready_)
    whole = whole && device_->fn.vkCreateSemaphore(device_->handle, &semaphore, nullptr, &s) == VK_SUCCESS;
  if (!whole) {
    release_images();
    release_semaphores();
    dxgi_->end();
    refuse_dxgi(why.empty() ? "no semaphore" : why.c_str());
    return false;
  }
  ++generation;
  took.made = ms_since(asked);
  if (config_.told)
    log(0, "swap chain %u: %ux%u, through DXGI by our own way, so that Windows' Auto HDR sees the pictures; %zu images, present mode %d, "
        "made in %.0f ms", generation, extent.width, extent.height, images.size(), int(mode), took.made);
  return true;
}

bool Swapchain::make(uint32_t width, uint32_t height, std::string* error) {
  const Functions& fn = device_->fn;
  const VkPhysicalDevice physical = device_->physical;
  const VkSurfaceKHR surface = surface_->handle;

  VkSurfaceCapabilitiesKHR caps{};
  VkResult r = fn.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, &caps);
  if (r != VK_SUCCESS) return fail(error, std::string("no surface capabilities: ") + result_name(r));

  tells_2_ = false;
  if (device_->features.present_wait_2) {
    VkSurfaceCapabilitiesPresentWait2KHR waits{VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_PRESENT_WAIT_2_KHR};
    VkSurfaceCapabilitiesPresentId2KHR ids{VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_PRESENT_ID_2_KHR, &waits};
    VkSurfaceCapabilities2KHR all{VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_2_KHR, &ids};
    const VkPhysicalDeviceSurfaceInfo2KHR asked{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SURFACE_INFO_2_KHR, nullptr, surface};
    tells_2_ = fn.vkGetPhysicalDeviceSurfaceCapabilities2KHR(physical, &asked, &all) == VK_SUCCESS && ids.presentId2Supported &&
               waits.presentWait2Supported;
  }

  // The size: the surface's own when it has one, else the window's within the limits.
  VkExtent2D size = caps.currentExtent;
  if (size.width == 0xFFFFFFFFu) {
    size.width = std::clamp(width, caps.minImageExtent.width, caps.maxImageExtent.width);
    size.height = std::clamp(height, caps.minImageExtent.height, caps.maxImageExtent.height);
  }

  // The old images and semaphores go in any case; a new swap chain gets its own.
  VkSwapchainKHR old = handle;
  release_images();
  release_semaphores();
  if (dxgi_) dxgi_->end();
  if (size.width == 0 || size.height == 0) {
    // Minimized: nothing to make until the window has a size again.
    if (old) fn.vkDestroySwapchainKHR(device_->handle, old, nullptr);
    handle = VK_NULL_HANDLE;
    extent = size;
    return true;
  }
  if (config_.by_dxgi && !old && make_by_dxgi(size)) return true;

  uint32_t count = 0;
  fn.vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, nullptr);
  std::vector<VkSurfaceFormatKHR> formats(count);
  if (count) fn.vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, formats.data());
  formats.resize(count);
  if (formats.empty()) return drop(error, "the surface has no formats");
  VkSurfaceFormatKHR chosen = formats[0];
  bool found = false;
  for (VkFormat wanted : {config_.format, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_B8G8R8A8_UNORM}) {
    for (const VkSurfaceFormatKHR& f : formats) {
      if (f.format == wanted && f.colorSpace == config_.color_space) {
        chosen = f;
        found = true;
        break;
      }
    }
    if (found) break;
  }
  if (formats.size() == 1 && formats[0].format == VK_FORMAT_UNDEFINED) {
    chosen.format = config_.format;  // the surface takes any format
    chosen.colorSpace = config_.color_space;
  }

  count = 0;
  fn.vkGetPhysicalDeviceSurfacePresentModesKHR(physical, surface, &count, nullptr);
  std::vector<VkPresentModeKHR> modes(count);
  if (count) fn.vkGetPhysicalDeviceSurfacePresentModesKHR(physical, surface, &count, modes.data());
  modes.resize(count);
  VkPresentModeKHR present_mode = VK_PRESENT_MODE_FIFO_KHR;  // every surface has it
  for (VkPresentModeKHR m : modes)
    if (m == config_.mode) present_mode = m;

  uint32_t image_count = std::max(config_.images, caps.minImageCount);
  if (caps.maxImageCount) image_count = std::min(image_count, caps.maxImageCount);

  VkImageUsageFlags usage = config_.usage & caps.supportedUsageFlags;
  if (usage != config_.usage) log(1, "the surface lacks some swap chain usage: 0x%x of 0x%x", usage, config_.usage);
  // A program writes the images in the format that was asked for alone. Another one (X11 gives BGRA8) need not take that.
  if (chosen.format != config_.format) usage &= ~VkImageUsageFlags(VK_IMAGE_USAGE_STORAGE_BIT);
  VkCompositeAlphaFlagBitsKHR alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
  if (!(caps.supportedCompositeAlpha & alpha)) {
    for (VkCompositeAlphaFlagBitsKHR a : {VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR, VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
                                          VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR})
      if (caps.supportedCompositeAlpha & a) {
        alpha = a;
        break;
      }
  }

  VkSwapchainCreateInfoKHR info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
  if (tells_2_) info.flags = VK_SWAPCHAIN_CREATE_PRESENT_ID_2_BIT_KHR | VK_SWAPCHAIN_CREATE_PRESENT_WAIT_2_BIT_KHR;
  info.surface = surface;
  info.minImageCount = image_count;
  info.imageFormat = chosen.format;
  info.imageColorSpace = chosen.colorSpace;
  info.imageExtent = size;
  info.imageArrayLayers = 1;
  info.imageUsage = usage;
  const uint32_t families[2] = {device_->graphics.family, device_->present_queue().family};
  if (families[0] != families[1]) {
    info.imageSharingMode = VK_SHARING_MODE_CONCURRENT;
    info.queueFamilyIndexCount = 2;
    info.pQueueFamilyIndices = families;
  } else {
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
  }
  info.preTransform = (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)
                          ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR
                          : caps.currentTransform;
  info.compositeAlpha = alpha;
  info.presentMode = present_mode;
  info.clipped = VK_TRUE;
  info.oldSwapchain = old;
  VkSwapchainKHR made = VK_NULL_HANDLE;
  const auto asked = std::chrono::steady_clock::now();
  {
    const InDriver in(*device_, "vkCreateSwapchainKHR", 0, window_of(*surface_));
    r = fn.vkCreateSwapchainKHR(device_->handle, &info, nullptr, &made);
  }
  took.made = ms_since(asked);
  if (old) {
    const auto ends = std::chrono::steady_clock::now();
    const InDriver in(*device_, "vkDestroySwapchainKHR", 0, window_of(*surface_));
    fn.vkDestroySwapchainKHR(device_->handle, old, nullptr);
    took.ended = ms_since(ends);
  }
  handle = VK_NULL_HANDLE;
  if (r != VK_SUCCESS) return fail(error, std::string("vkCreateSwapchainKHR failed: ") + result_name(r));
  handle = made;
  ++generation;
  format = chosen.format;
  color_space = chosen.colorSpace;
  mode = present_mode;
  extent = size;
  this->usage = usage;

  count = 0;
  fn.vkGetSwapchainImagesKHR(device_->handle, handle, &count, nullptr);
  images.resize(count);
  fn.vkGetSwapchainImagesKHR(device_->handle, handle, &count, images.data());
  images.resize(count);
  if (!make_views(error)) return false;
  // One acquire semaphore, or fence, more than images, so that one is always free; one ready semaphore for each image, and
  // one more where the picture goes over to a queue of its own.
  VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
  if (config_.image_fence && !arrived_ && device_->graphics.timeline && fn.vkSignalSemaphore) {
    VkSemaphoreTypeCreateInfo counts{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    counts.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    const VkSemaphoreCreateInfo timeline{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &counts};
    if (fn.vkCreateSemaphore(device_->handle, &timeline, nullptr, &arrived_) != VK_SUCCESS)
      return drop(error, "no semaphore");
    last_value_ = told_ = owed_ = 0;
    device_->graphics.set_word([this] { return look(); }, [this] { return numbers(); }, [this] { return nudge(); });
  }
  {
    const std::lock_guard<std::mutex> hold(arrivals_);
    acquire_.resize(images.size() + 1);
  }
  const VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
  for (AcquireSlot& a : acquire_)
    if ((arrived_ ? fn.vkCreateFence(device_->handle, &fence, nullptr, &a.fence)
                  : fn.vkCreateSemaphore(device_->handle, &semaphore, nullptr, &a.semaphore)) != VK_SUCCESS)
      return drop(error, "no semaphore");
  ready_.resize(images.size());
  if (device_->presenter.valid() && hands_over) handed_over_.resize(images.size());
  for (std::vector<VkSemaphore>* all : {&ready_, &handed_over_})
    for (VkSemaphore& s : *all)
      if (fn.vkCreateSemaphore(device_->handle, &semaphore, nullptr, &s) != VK_SUCCESS) return drop(error, "no semaphore");
  if (config_.told)
    log(0, "swap chain %u: %ux%u, format %d, %zu images, present mode %d, %s tells the card when one is free", generation,
        extent.width, extent.height, int(format), images.size(), int(mode), arrived_ ? "the program" : "the driver");
  return true;
}

void Swapchain::destroy(bool keep) {
  if (!device_) {
    if (!keep) dxgi_.reset();
    return;
  }
  const auto asked = std::chrono::steady_clock::now();
  if (made() || !acquire_.empty()) device_->wait_idle();
  took.idle = ms_since(asked);
  release_images();
  // Before the fences: the driver may still mean to signal one for an image that never came.
  if (handle) {
    const InDriver in(*device_, "vkDestroySwapchainKHR", 0, window_of(*surface_));
    device_->fn.vkDestroySwapchainKHR(device_->handle, handle, nullptr);
  }
  if (dxgi_) dxgi_->end();
  took.ended = ms_since(asked) - took.idle;
  handle = VK_NULL_HANDLE;
  release_semaphores();
  if (arrived_) {
    device_->graphics.set_word(nullptr);
    device_->fn.vkDestroySemaphore(device_->handle, arrived_, nullptr);
    arrived_ = VK_NULL_HANDLE;
  }
  device_ = nullptr;
  surface_ = nullptr;
  if (!keep) dxgi_.reset();
}

// Every image that is there by now, in the order in which they were asked for: the submits that wait for them go on.
// True while a submit still waits for one.
bool Swapchain::look() {
  const std::lock_guard<std::mutex> hold(arrivals_);
  return look_locked();
}

bool Swapchain::look_locked() {
  const auto now = std::chrono::steady_clock::now();
  const auto step = std::min<std::chrono::steady_clock::duration>(now - looked_, kOneLook);
  looked_ = now;
  if (owed_ > told_) tell_locked(owed_);
  for (size_t i = 0; i < acquire_.size(); ++i) {
    AcquireSlot& a = acquire_[(next_acquire_ + i) % acquire_.size()];
    if (a.image != Image::kAsked) continue;
    if (device_->note(device_->fn.vkGetFenceStatus(device_->handle, a.fence), "vkGetFenceStatus") != VK_SUCCESS) {
      // The value of the next one would let this one's submit go on too, so there is no look at it.
      if (!a.waited) continue;
      // The thread that shows gives up long before this, unless it stands in the driver itself.
      if ((a.stood += step) < kNobodyGaveUp) return true;
      log(2, "nobody told the card for %d s whether the window's image is free: it goes on without", int(kNobodyGaveUp.count()));
      give_up_locked(a.value);
      continue;
    }
    a.image = Image::kThere;
    if (a.waited) tell_locked(a.value);
  }
  return owed_ > told_;
}

// For the lines of a stop: what the window's images are at.
std::string Swapchain::numbers() {
  const std::unique_lock<std::mutex> hold(arrivals_, std::try_to_lock);
  if (!hold) return "a thread holds its lock";
  uint64_t value = 0;
  const VkResult read = device_->fn.vkGetSemaphoreCounterValue(device_->handle, arrived_, &value);
  std::string text = "swap chain " + std::to_string(generation) + ", asked for image " + std::to_string(last_value_) +
                     " (each " + std::to_string(kPerImage) + " more), told the card up to " + std::to_string(told_) + " (the semaphore " +
                     (read == VK_SUCCESS ? std::to_string(value) : result_name(read)) + "), " +
                     std::to_string(image_waits_) + " submits had to wait";
  for (size_t i = 0; i < acquire_.size(); ++i) {
    const AcquireSlot& a = acquire_[(next_acquire_ + i) % acquire_.size()];
    if (a.image == Image::kNone) continue;
    text += "; image " + std::to_string(a.value) + (a.image == Image::kAsked   ? " asked for"
                                                    : a.image == Image::kThere ? " there"
                                                                               : " given up") +
            (a.waited ? ", a submit waited" : "") + ", its fence " +
            result_name(device_->fn.vkGetFenceStatus(device_->handle, a.fence));
  }
  return text;
}

// For a card that stands though every image it needs was told: one value more, below that of the first image that is not
// there. 0 when none is left.
uint64_t Swapchain::nudge() {
  const std::unique_lock<std::mutex> hold(arrivals_, std::try_to_lock);
  if (!hold) return 0;
  look_locked();
  uint64_t end = last_value_ + kPerImage, value = told_;
  for (const AcquireSlot& a : acquire_)
    if (a.image == Image::kAsked) end = std::min(end, a.value);
  for (const AcquireSlot& a : acquire_)
    if (a.image != Image::kNone && a.value < end) value = std::max(value, a.value);
  if (++value >= end) return 0;
  tell_locked(value);
  return told_ == value ? value : 0;
}

void Swapchain::tell_locked(uint64_t value) {
  if (value <= told_ || device_->stuck()) return;  // stuck: it was told far more already
  VkSemaphoreSignalInfo signal{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO};
  signal.semaphore = arrived_;
  signal.value = value;
  const VkResult made = device_->note(device_->fn.vkSignalSemaphore(device_->handle, &signal), "vkSignalSemaphore");
  if (made == VK_SUCCESS) {
    told_ = value;
    if (owed_ <= told_) owed_ = 0;
    return;
  }
  // The submit stands until the card is told, so the next look tries again.
  if (!owed_) log(2, "the card cannot be told that the window's image is free: %s", result_name(made));
  owed_ = std::max(owed_, value);
}

void Swapchain::give_up_locked(uint64_t value) {
  for (AcquireSlot& a : acquire_)
    if (a.image == Image::kAsked && a.value <= value) a.image = Image::kGivenUp;
  tell_locked(value);
}

void Swapchain::give_up(const Frame& frame) {
  if (!arrived_) return;
  const std::lock_guard<std::mutex> hold(arrivals_);
  if (acquire_[frame.slot].value == frame.value) give_up_locked(frame.value);
}

uint64_t Swapchain::image_waits() {
  const std::lock_guard<std::mutex> hold(arrivals_);
  return image_waits_;
}

Queue::Wait Swapchain::wait(const Frame& frame, VkPipelineStageFlags stages) {
  Queue::Wait w;
  w.stages = stages;
  if (!arrived_) {
    w.semaphore = frame.acquired;
    return w;
  }
  const std::lock_guard<std::mutex> hold(arrivals_);
  AcquireSlot& a = acquire_[frame.slot];
  if (a.value != frame.value || a.image != Image::kAsked) return w;
  if (device_->note(device_->fn.vkGetFenceStatus(device_->handle, a.fence), "vkGetFenceStatus") == VK_SUCCESS) {
    a.image = Image::kThere;
    return w;
  }
  a.waited = true;
  a.stood = {};
  ++image_waits_;
  w.semaphore = arrived_;
  w.value = a.value;
  return w;
}

// The wait for a fence of the window's image that lasts as long as it is told to. A player's Intel Arc under Windows came back
// at once from vkWaitForFences with an image that was not free yet (31 December 2026: each of 254 waits), and who counts
// waits then gives up an image within a few ms that the next refresh would have brought. So the rest of the time is waited here.
void Swapchain::wait_for_image(VkFence fence, uint64_t timeout_ns) {
  using Clock = std::chrono::steady_clock;
  const Clock::time_point begin = Clock::now();
  const auto passed = [&] { return uint64_t(std::chrono::nanoseconds(Clock::now() - begin).count()); };
  const auto there = [&] { return device_->note(device_->fn.vkGetFenceStatus(device_->handle, fence), "vkGetFenceStatus") != VK_NOT_READY; };
  const VkResult waited = device_->note(device_->fn.vkWaitForFences(device_->handle, 1, &fence, VK_TRUE, timeout_ns), "vkWaitForFences");
  if ((waited != VK_SUCCESS && waited != VK_TIMEOUT) || there()) return;
  // A clock and the driver's timer need not agree to the last part of a millisecond.
  if (const uint64_t took = passed(); took < timeout_ns / 2 && !ends_early_.exchange(true))
    log(1, "the driver's wait for the window's image ended after %.2f of %.0f ms with %s, and the image is not there: the program waits itself",
        double(took) / 1e6, double(timeout_ns) / 1e6, result_name(waited));
  while (!device_->lost() && passed() < timeout_ns) {
    if (!doze()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    if (there()) return;
  }
}

Swapchain::Arrival Swapchain::arrives(const Frame& frame, uint64_t timeout_ns) {
  if (!arrived_) return Arrival::kThere;
  const AcquireSlot& a = acquire_[frame.slot];
  const auto now = [&] {
    const std::lock_guard<std::mutex> hold(arrivals_);
    look_locked();
    if (a.value != frame.value || a.image == Image::kGivenUp) return Arrival::kGivenUp;
    return a.image == Image::kThere ? Arrival::kThere : Arrival::kLate;
  };
  const Arrival first = now();
  if (first != Arrival::kLate || !timeout_ns) return first;
  wait_for_image(a.fence, timeout_ns);
  return now();
}

Swapchain::Status Swapchain::acquire(Frame& out, uint64_t timeout_ns) {
  if (!device_) return Status::kFailed;
  if (!made()) return Status::kZeroSize;
  // A lost device (Device::lost) fails here and in present: no image is shown any more.
  if (device_->lost()) return Status::kFailed;
  if (by_dxgi()) {
    // It is free when it comes, so no submit waits for it.
    const int free = dxgi_->acquire(timeout_ns);
    if (free < 0) return Status::kTimeout;
    out = Frame();
    out.index = uint32_t(free);
    out.image = images[out.index];
    out.view = views[out.index];
    out.ready = ready_[out.index];
    return Status::kOk;
  }
  AcquireSlot& slot = acquire_[next_acquire_];
  if (arrived_) {
    // All of the slots are out and the oldest image has not come yet. Its fence is used again, so it must have.
    std::unique_lock<std::mutex> hold(arrivals_);
    look_locked();
    if (slot.image == Image::kAsked && timeout_ns) {
      hold.unlock();
      const InDriver in(*device_, "vkWaitForFences", timeout_ns);
      wait_for_image(slot.fence, timeout_ns);
      hold.lock();
      look_locked();
    }
    if (slot.image == Image::kAsked || slot.image == Image::kGivenUp) return Status::kTimeout;
    if (slot.image == Image::kThere) device_->fn.vkResetFences(device_->handle, 1, &slot.fence);
    slot.image = Image::kNone;
  }
  // The submit that waited for this semaphore last must have run, or the semaphore may still be in use.
  if (slot.point && !device_->graphics.wait(slot.point, timeout_ns)) {
    return device_->lost() ? Status::kFailed : Status::kTimeout;
  }
  uint32_t index = 0;
  const auto ask = [&](uint64_t patience) {
    if (arrived_) look();  // the submit of the picture before may wait for its own image meanwhile
    const InDriver in(*device_, "vkAcquireNextImageKHR", patience, window_of(*surface_), waits_for_screen(mode));
    return device_->note(device_->fn.vkAcquireNextImageKHR(device_->handle, handle, patience, slot.semaphore, slot.fence,
                                                           &index),
                         "vkAcquireNextImageKHR");
  };
  const VkResult r = config_.sleep_for_image ? wait_asleep(ask, timeout_ns) : ask(timeout_ns);
  switch (r) {
    case VK_SUCCESS:
    case VK_SUBOPTIMAL_KHR:
      break;
    case VK_TIMEOUT:
    case VK_NOT_READY:
      return Status::kTimeout;
    case VK_ERROR_OUT_OF_DATE_KHR:
      return Status::kOutOfDate;
    default:
      log(2, "vkAcquireNextImageKHR failed: %s", result_name(r));
      return Status::kFailed;
  }
  out.slot = next_acquire_;
  out.index = index;
  out.image = images[index];
  out.view = views[index];
  out.acquired = arrived_ ? arrived_ : slot.semaphore;
  {
    const std::lock_guard<std::mutex> hold(arrivals_);
    if (arrived_) {
      out.value = slot.value = last_value_ += kPerImage;
      slot.image = Image::kAsked;
      slot.waited = false;
    }
    next_acquire_ = (next_acquire_ + 1) % uint32_t(acquire_.size());
  }
  out.ready = ready_[index];
  return r == VK_SUBOPTIMAL_KHR ? Status::kSuboptimal : Status::kOk;
}

Swapchain::Status Swapchain::present(const Frame& frame, uint64_t point, uint64_t id, bool in_order) {
  if (!device_ || !made()) return Status::kFailed;
  if (by_dxgi()) {
    surface_->ask_window();
    if (dxgi_->present(frame.index, frame.ready) == VK_SUCCESS) return Status::kOk;
    if (!device_->lost()) refuse_dxgi("no picture could be shown");
    return Status::kFailed;
  }
  // The acquire semaphore of this frame is free again once that submit has run.
  if (!arrived_ && frame.slot < acquire_.size() && acquire_[frame.slot].semaphore == frame.acquired)
    acquire_[frame.slot].point = point;
  VkPresentInfoKHR info{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
  info.waitSemaphoreCount = 1;
  info.pWaitSemaphores = &frame.ready;
  info.swapchainCount = 1;
  info.pSwapchains = &handle;
  info.pImageIndices = &frame.index;
  VkPresentIdKHR named{VK_STRUCTURE_TYPE_PRESENT_ID_KHR};
  named.swapchainCount = 1;
  named.pPresentIds = &id;
  VkPresentId2KHR named_2{VK_STRUCTURE_TYPE_PRESENT_ID_2_KHR};
  named_2.swapchainCount = 1;
  named_2.pPresentIds = &id;
  if (id && tells()) info.pNext = tells_2_ ? static_cast<const void*>(&named_2) : &named;
  surface_->ask_window();
  const bool hands_over_now = !in_order && !handed_over_.empty();
  const VkResult r = device_->present_queue().present(info, hands_over_now ? handed_over_[frame.index] : VkSemaphore(VK_NULL_HANDLE),
                                                      window_of(*surface_), waits_for_screen(mode));
  switch (r) {
    case VK_SUCCESS: return Status::kOk;
    case VK_SUBOPTIMAL_KHR: return Status::kSuboptimal;
    case VK_ERROR_OUT_OF_DATE_KHR: return Status::kOutOfDate;
    default:
      log(2, "vkQueuePresentKHR failed: %s", result_name(r));
      return Status::kFailed;
  }
}

bool Swapchain::wait_until_seen(uint64_t id, uint64_t timeout_ns) const {
  if (!tells() || !handle) return false;
  VkPresentWait2InfoKHR info{VK_STRUCTURE_TYPE_PRESENT_WAIT_2_INFO_KHR};
  info.presentId = id;
  info.timeout = timeout_ns;
  const VkResult r = tells_2_ ? device_->fn.vkWaitForPresent2KHR(device_->handle, handle, &info)
                              : device_->fn.vkWaitForPresentKHR(device_->handle, handle, id, timeout_ns);
  return r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR;
}

}  // namespace bf::render::backend
