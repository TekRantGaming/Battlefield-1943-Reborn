// Our present on the window (task T-0210). presenter.h says what is done and where the rules come from.
#include "presenter.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <thread>
#include <utility>

namespace bf::render::present {
namespace {

using Clock = std::chrono::steady_clock;
constexpr int kStartTries = 4;  // of the first swap chain, 50 to 200 ms apart
constexpr std::chrono::milliseconds kFirstPause{50}, kLongestPause{1000};  // between two rescues, doubled each time
constexpr uint32_t kTold = 5, kToldAgain = 200;                            // the rescues that get a line in the log
constexpr std::chrono::milliseconds kImageLook{100};                       // one look for an image (within_patience)
// For each step of a picture on its way to the window, so that no window holds up the game.
constexpr std::chrono::milliseconds kCopyWait{100};
// Images that never come, again and again (Presenter::again_): so often a new swap chain is tried at once.
constexpr uint32_t kAtOnceAgain = 3;
// And where the driver's wait for an image is known to end early, so often until the driver itself tells the card.
constexpr uint32_t kDriversWay = 6;
// How often it is looked how many of the frames the window got, and so many lines at the most (tell_shown).
constexpr std::chrono::seconds kLookShown{10};
constexpr uint32_t kTellShown = 60;
constexpr std::chrono::milliseconds kPauseAgain{500}, kLongestAgain{4000};
constexpr std::chrono::seconds kAwayAgain{10};  // a window that nobody sees, should what says so be wrong
double since(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }

}  // namespace

bool Presenter::create(backend::Device& device, backend::Surface& surface, uint32_t width, uint32_t height,
                       const PresenterConfig& config, std::string* error) {
  destroy();
  device_ = &device;
  surface_ = &surface;
  config_ = config;
  show_when_.store(config.show_when);
  image_fence_.store(config.image_fence);
  in_order_.store(config.in_order);
  width_ = width;
  height_ = height;
  if (config_.allocator && device_->graphics.timeline) {
    copy_queue_ = &device_->present_queue();
    if (copy_queue_->family != device_->graphics.family) copy_queue_ = &device_->graphics;
    if (!copy_pool_.create(*device_, *copy_queue_)) copy_queue_ = nullptr;
  }
  look_at_screen(true);
  // The pages before the game had a swap chain on this window a moment ago.
  for (int tries = 1; !surface_->handle || !make(error); ++tries) {
    if (tries >= kStartTries || device_->lost()) {
      destroy();
      return false;
    }
    std::this_thread::sleep_for(kFirstPause * (1 << (tries - 1)));
    surface_->remake(error);
  }
  return true;
}

void Presenter::destroy() {
  std::lock_guard<std::shared_mutex> alone(seen_lock_);
  swapchain_.destroy();
  if (!drawn_.empty()) device_->wait_idle();
  for (const std::unique_ptr<Drawn>& drawn : drawn_) end_drawn(*drawn);
  drawn_.clear();
  own_ = nullptr;
  copy_pool_.destroy();
  copy_queue_ = nullptr;
  device_ = nullptr;
  surface_ = nullptr;
  applied_.clear();
  acquired_ = false;
  frame_ = backend::Swapchain::Frame();
  handed_.clear();
  showing_ = false;
  ahead_.clear();
  held_ = 0;
  changed_ = broken_ = gone_ = false;
  again_ = 0;
  shown_at_loss_ = 0;
  away_ = away_told_ = false;
  next_chain_ = Clock::time_point();
  tries_ = 0;
  last_shown_ = 0;
  lost_ = LostImages();
  avoided_.clear();
  points_.clear();
  copies_ = copies_given_ = 0;
  copy_points_ = {};
  frame_count_ = 0;
  looked_shown_ = Clock::time_point();
  frames_then_ = shown_then_ = lost_then_ = 0;
  told_shown_ = 0;
  stats_ = Stats();
}

void Presenter::set_force_vsync(bool on) { force_vsync_ = on; }

void Presenter::look_at_screen(bool now) {
  if (config_.dxgi == DxgiUse::kNever || surface_->window.kind != backend::WindowKind::kWin32) return;
  if (!now && since(looked_at_screen_) < 1000.0) return;
  looked_at_screen_ = Clock::now();
  const bool on = config_.dxgi == DxgiUse::kAlways ||
                  ((config_.dxgi == DxgiUse::kHdr || device_->driver_id == VK_DRIVER_ID_NVIDIA_PROPRIETARY) &&
                   backend::hdr_on_screen(surface_->window.window));
  dxgi_wanted_ = on && !backend::Swapchain::dxgi_refused();
}

bool Presenter::make(std::string* error) {
  // Made with the mode and the V-Sync it is presented with, so the first present needs no second swap chain (issue
  // 26). NativeXRenderer presents with V-Sync off (sync interval 0): DiligentCore's default modes are then MAILBOX,
  // IMMEDIATE, FIFO.
  const std::string mode = wanted_present_mode(vsync_.load(), force_vsync_, config_.present_mode);
  const bool vsync_mailbox = config_.vsync_mailbox && !force_vsync_;
  uint32_t count = 0;
  const auto& fn = device_->fn;
  fn.vkGetPhysicalDeviceSurfacePresentModesKHR(device_->physical, surface_->handle, &count, nullptr);
  std::vector<VkPresentModeKHR> supported(count);
  if (count) fn.vkGetPhysicalDeviceSurfacePresentModesKHR(device_->physical, surface_->handle, &count, supported.data());
  supported.resize(count);
  backend::SwapchainConfig config;
  config.mode = pick_present_mode(present_modes_for(mode, vsync_mailbox), false, supported);
  if (!avoided_.empty() && (mode != applied_ || since(avoided_at_) > kModeAvoided * 1000.0)) avoided_.clear();
  // On Linux never FIFO instead: there it can stand for as long as nobody sees the window (vsync_mailbox).
  const bool fifo_too = surface_->window.kind == backend::WindowKind::kWin32;
  if (const VkPresentModeKHR other = present_mode_instead(config.mode, supported, avoided_, fifo_too); other != config.mode) {
    if (again_ <= kAtOnceAgain)
      backend::log(1, "present mode %d for now, not %d, with which the window's images did not come", int(other),
                   int(config.mode));
    config.mode = other;
  }
  config.images = config_.images;
  config.by_dxgi = dxgi_wanted_ && config.mode != VK_PRESENT_MODE_FIFO_KHR;
  config.sleep_for_image = config_.sleep_for_image;
  config.image_fence = applied_fence_ = image_fence_.load();
  config.told = again_ <= kAtOnceAgain;
  // The guest's front buffer is already gamma corrected: RGBA8 UNORM, no sRGB. A copy source too, for the pictures.
  config.format = VK_FORMAT_R8G8B8A8_UNORM;
  config.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  if (storage_) config.usage |= VK_IMAGE_USAGE_STORAGE_BIT;
  std::lock_guard<std::shared_mutex> alone(seen_lock_);
  swapchain_.destroy(true);  // waits for the device
  if (!swapchain_.create(*device_, *surface_, config, width_, height_, error)) {
    // Every window has V-Sync's mode. Overlays of other programs refused the others (NativeXRenderer's issue 26: a
    // player's PC with six of them).
    const VkPresentModeKHR refused = config.mode;
    config.mode = VK_PRESENT_MODE_FIFO_KHR;
    if (refused == config.mode || device_->lost() ||
        !swapchain_.create(*device_, *surface_, config, width_, height_, error))
      return false;
    backend::log(1, "the window takes no swap chain of present mode %d: one with V-Sync instead", int(refused));
  }
  applied_ = mode;
  applied_dxgi_ = dxgi_wanted_ = dxgi_wanted_ && !backend::Swapchain::dxgi_refused();
  gone_ = false;
  last_shown_ = 0;
  tells_.store(swapchain_.tells());
  applied_storage_ = storage_;
  ++stats_.rebuilt;
  return true;
}

bool Presenter::rescue() {
  const Clock::time_point now = Clock::now();
  if (!tries_) broke_ = now;
  else if (now < next_try_) return false;
  if (device_->lost()) return false;
  ++tries_;
  ++stats_.rescues;
  next_try_ = now + std::min(kLongestPause, kFirstPause * (1u << std::min(tries_ - 1, 10u)));
  const bool told = (tries_ <= kTold || tries_ % kToldAgain == 0) && again_ <= kAtOnceAgain;
  std::string why;
  bool shows = false;
  double locked = 0.0, surface = 0.0;  // ms, for the log: until nobody waited for a picture of the old one any more
  {
    std::lock_guard<std::shared_mutex> alone(seen_lock_);
    locked = since(now);
    swapchain_.destroy(true);  // waits for the device
    const Clock::time_point ended = Clock::now();
    shows = surface_->remake(&why);
    surface = since(ended);
  }
  if (shows) {
    VkBool32 takes = VK_FALSE;
    device_->fn.vkGetPhysicalDeviceSurfaceSupportKHR(device_->physical, device_->present_queue().family,
                                                     surface_->handle, &takes);
    if (!(shows = takes == VK_TRUE)) why = "the graphics card presents to this window no longer";
  }
  if (!shows || !make(&why)) {
    if (told) backend::log(2, "no swap chain on the window (try %u): %s", tries_, why.c_str());
    return false;
  }
  stats_.ended_ms = std::max(stats_.ended_ms, swapchain_.took.ended);
  constexpr double kLong = 300.0;  // ms: the game stood so long for it, which is always told
  if (told || since(now) > kLong)
    backend::log(1, "the window has a new swap chain, from nothing, %.0f ms after the old one was given up (try %u). It took "
                 "%.0f ms: %.0f for our own thread, %.0f until the card had nothing to do, %.0f for the driver to end the old "
                 "one, %.0f for the surface and %.0f to make the new one",
                 since(broke_), tries_, since(now), locked, swapchain_.took.idle, swapchain_.took.ended, surface,
                 swapchain_.took.made);
  changed_ = broken_ = false;
  return swapchain_.made();
}

bool Presenter::make_again() {
  const Clock::time_point began = Clock::now();
  changed_ = false;
  // ApplyPresentMode: a new swap chain when Reborn's V-Sync or the cvar asks for another mode, or another use.
  const bool other_mode = wanted_present_mode(vsync_.load(), force_vsync_, config_.present_mode) != applied_;
  if (other_wanted()) {
    stats_.mode_changes += other_mode;
    broken_ = !make(nullptr);
  } else {
    std::lock_guard<std::shared_mutex> alone(seen_lock_);
    broken_ = !swapchain_.rebuild(width_, height_);
    tells_.store(swapchain_.tells());
  }
  stats_.failures += broken_;
  constexpr double kLong = 100.0;  // ms
  const backend::Swapchain::Took& took = swapchain_.took;
  if (const double all = since(began); all > kLong && again_ <= kAtOnceAgain)
    backend::log(0, "the new swap chain took %.0f ms: %.0f until the card had nothing to do, %.0f for the driver to end the old one, "
                 "%.0f for it to make the new one, %.0f for the rest",
                 all, took.idle, took.ended, took.made, all - took.idle - took.ended - took.made);
  return !broken_ && swapchain_.made();
}

bool Presenter::update_size(uint32_t width, uint32_t height) {
  if (!device_ || !width || !height) return false;
  if (width == width_ && height == height_) return true;
  std::lock_guard<std::mutex> hold(lock_);
  width_ = width;
  height_ = height;
  changed_ = true;
  return true;
}

bool Presenter::ready_within(std::chrono::milliseconds patience) {
  std::unique_lock<std::mutex> hold(lock_);
  return ready_.wait_for(hold, patience, [this] { return !ahead_.empty() || (handed_.empty() && !showing_); });
}

void Presenter::end_drawn(Drawn& drawn) {
  if (drawn.view) device_->fn.vkDestroyImageView(device_->handle, drawn.view, nullptr);
  if (drawn.image.handle) config_.allocator->destroy(drawn.image);
  drawn.view = VK_NULL_HANDLE;
  drawn.image = backend::Image();
}

bool Presenter::make_drawn(Drawn& out) {
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = swapchain_.format;
  info.extent = {swapchain_.extent.width, swapchain_.extent.height, 1};
  info.mipLevels = info.arrayLayers = 1;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = out.usage = swapchain_.usage;  // a copy source among them (make)
  info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  if (!config_.allocator->make_image(info, backend::MemoryUse::kDevice, out.image)) return false;
  VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  view.image = out.image.handle;
  view.viewType = VK_IMAGE_VIEW_TYPE_2D;
  view.format = info.format;
  view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  if (device_->fn.vkCreateImageView(device_->handle, &view, nullptr, &out.view) == VK_SUCCESS) return true;
  end_drawn(out);
  return false;
}

Presenter::Drawn* Presenter::take_drawn() {
  Drawn* out = nullptr;
  if (!(swapchain_.usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) || !(swapchain_.usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT)) return nullptr;
  {
    std::lock_guard<std::mutex> hold(lock_);
    for (const std::unique_ptr<Drawn>& drawn : drawn_)
      if (!drawn->held && device_->graphics.passed(drawn->point) && copy_queue_->passed(drawn->copied)) out = drawn.get();
    if (!out && drawn_.size() <= swapchain_.images.size()) out = drawn_.emplace_back(std::make_unique<Drawn>()).get();
    if (!out) return nullptr;
    out->held = true;
  }
  const VkExtent3D& size = out->image.extent;
  if (!out->view || size.width != swapchain_.extent.width || size.height != swapchain_.extent.height ||
      out->image.format != swapchain_.format || out->usage != swapchain_.usage) {
    end_drawn(*out);
    if (!make_drawn(*out)) {
      std::lock_guard<std::mutex> hold(lock_);
      out->held = false;
      return nullptr;
    }
  }
  out->point = out->copied = 0;
  out->copy_to = VK_NULL_HANDLE;
  return out;
}

bool Presenter::place_to_draw() {
  using Arrival = backend::Swapchain::Arrival;
  Arrival now = swapchain_.arrives(frame_, 0);
  if (now == Arrival::kThere && !config_.copy_all) return true;
  if ((own_ = take_drawn())) return true;
  // No memory, or the window's images take no copy. Whoever shows goes first, and nobody else waits for this image.
  {
    std::unique_lock<std::mutex> hold(lock_);
    ready_.wait(hold, [this] { return handed_.empty() && !showing_; });
    stats_.not_copied += now != Arrival::kThere;
  }
  const auto begun = Clock::now();
  const auto patience = tries_ > 1 || again() ? config_.image_patience / 8 : config_.image_patience;
  if (now == Arrival::kLate)
    within_patience(last_shown_, patience, [&](std::chrono::nanoseconds part) {
      now = swapchain_.arrives(frame_, uint64_t(part.count()));
      return now != Arrival::kLate;
    });
  if (now == Arrival::kThere) return true;
  if (!device_->lost()) {
    image_lost("for this picture", since(begun), last_shown_);
    swapchain_.give_up(frame_);
  }
  std::lock_guard<std::mutex> hold(lock_);
  held_ = 0;
  ahead_.clear();
  changed_ = broken_ = true;
  acquired_ = false;
  return false;
}

bool Presenter::begin(VkCommandBuffer cmd, PassTarget& target) {
  acquired_ = false;
  own_ = nullptr;
  if (!device_) return false;
  look_at_screen(false);
  // Another mode is taken as a new size is: the image that is held is shown before it.
  const bool other = other_wanted();
  {
    // Looked at and taken under one lock. The thread that shows lets the images go that were acquired ahead when one never
    // came, and may still have pictures of that swap chain: then this thread waits until it has none.
    std::unique_lock<std::mutex> hold(lock_);
    ready_.wait(hold, [this] { return !ahead_.empty() || (handed_.empty() && !showing_); });
    if (other) changed_ = true;
    if (!ahead_.empty()) {
      frame_ = ahead_.front();
      ahead_.erase(ahead_.begin());
      ++stats_.ahead;
      acquired_ = true;
    }
  }
  if (!acquired_) {
    // Nobody shows, and no image is held.
    if (!may_try_again()) return false;
    if (broken_ ? !rescue() : (changed_ || !swapchain_.made()) && !make_again()) return false;
    backend::Swapchain::Status status = acquire(frame_, false, true);
    if (status == backend::Swapchain::Status::kOutOfDate) {
      ++stats_.out_of_date;
      if (!make_again()) return false;
      status = acquire(frame_, false, true);
    }
    if (status != backend::Swapchain::Status::kOk && status != backend::Swapchain::Status::kSuboptimal) {
      ++stats_.failures;
      broken_ = status == backend::Swapchain::Status::kFailed || status == backend::Swapchain::Status::kTimeout;
      return false;
    }
    held_ = 1;
    acquired_ = true;
  }
  if (in_order() && !place_to_draw()) return false;
  VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  barrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  barrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.image = own_ ? own_->image.handle : frame_.image;
  barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  device_->fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                   VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0, nullptr, 1,
                                   &barrier);
  target = {own_ ? own_->view : frame_.view, swapchain_.format, swapchain_.extent.width, swapchain_.extent.height};
  if (swapchain_.usage & VK_IMAGE_USAGE_STORAGE_BIT) target.storage = barrier.image;
  return true;
}

void Presenter::end(VkCommandBuffer cmd, VkBuffer copy_to) {
  if (!acquired_) return;
  const auto& fn = device_->fn;
  VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.image = frame_.image;
  barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  barrier.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  VkPipelineStageFlags src = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  if (own_) {
    barrier.image = own_->image.handle;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    fn.vkCmdPipelineBarrier(cmd, src, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    own_->copy_to = copy_to;
    return;
  }
  if (copy_to) {
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    fn.vkCmdPipelineBarrier(cmd, src, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {swapchain_.extent.width, swapchain_.extent.height, 1};
    fn.vkCmdCopyImageToBuffer(cmd, frame_.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, copy_to, 1, &copy);
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barrier.srcAccessMask = 0;
    src = VK_PIPELINE_STAGE_TRANSFER_BIT;
  }
  barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
  barrier.dstAccessMask = 0;
  fn.vkCmdPipelineBarrier(cmd, src, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
}

backend::Queue::Wait Presenter::wait() {
  constexpr VkPipelineStageFlags kStages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  if (acquired_ && !own_) return swapchain_.wait(frame_, kStages);
  backend::Queue::Wait w;
  w.stages = kStages;
  return w;
}

bool Presenter::within_patience(uint64_t point, std::chrono::milliseconds patience,
                                const std::function<bool(std::chrono::nanoseconds)>& look) {
  // The time counts from when the card is through with what came before: a card that other programs fill, or that has
  // seconds of work, holds its images longer than any limit. Looks are counted and not the clock, which goes on while the
  // PC sleeps. An image that nobody would see is not worth the whole time.
  const auto short_one = config_.image_patience / 8;
  for (uint32_t looks = 0; !device_->lost();) {
    const bool through = device_->graphics.passed(point);
    if (look(kImageLook)) return true;
    looks = through ? looks + 1 : 0;
    if (looks * kImageLook >= patience || (looks * kImageLook >= short_one && !window_there())) return false;
  }
  return false;
}

bool Presenter::may_try_again() {
  // Nobody shows, so nobody else changes these.
  if (away_ && window_there()) {
    std::lock_guard<std::mutex> hold(lock_);
    away_ = away_told_ = false;
    next_chain_ = Clock::time_point();
  }
  return Clock::now() >= next_chain_;
}

bool Presenter::image_there(const Handed& picture) {
  if (!swapchain_.by_fence()) return true;
  using Arrival = backend::Swapchain::Arrival;
  const backend::Swapchain::Frame& frame = picture.frame;
  if (gone_) {
    swapchain_.give_up(frame);
    return false;
  }
  Arrival now = swapchain_.arrives(frame, 0);
  if (now == Arrival::kThere) return true;
  const auto begin = Clock::now();
  // The card stands meanwhile, and soon the game. Where a new swap chain did not help it goes on sooner.
  const auto patience = tries_ > 1 || again() ? config_.image_patience / 8 : config_.image_patience;
  within_patience(picture.point ? picture.point - 1 : 0, patience, [&](std::chrono::nanoseconds part) {
    if (now == Arrival::kLate) now = swapchain_.arrives(frame, uint64_t(part.count()));
    return now != Arrival::kLate;
  });
  const bool there = now == Arrival::kThere;
  const double ms = since(begin);
  {
    std::lock_guard<std::mutex> hold(lock_);
    ++stats_.images_late;
    stats_.image_ms += ms;
  }
  if (there || device_->lost()) return there;
  image_lost("of a picture that is drawn", ms, picture.point);
  swapchain_.give_up(frame);  // after the line in the log, which says where the card stood
  return false;
}

backend::Swapchain::Status Presenter::acquire(backend::Swapchain::Frame& out, bool spare, bool draws) {
  if (!swapchain_.by_fence()) return swapchain_.acquire(out);
  auto status = backend::Swapchain::Status::kTimeout;
  const auto begin = Clock::now();
  // While the thread that shows waits the game goes on without pictures, and an image that the desktop lets go is there at
  // once. So where new swap chains did not help it waits longer each time.
  const uint32_t before = again();
  auto patience = config_.image_patience;
  if (tries_ > 1 || (draws && before)) patience /= 8;
  else if (before > kAtOnceAgain) patience *= 1 << std::min(before - kAtOnceAgain, 4u);
  const bool answered = within_patience(last_shown_, patience, [&](std::chrono::nanoseconds part) {
    status = swapchain_.acquire(out, uint64_t(part.count()));
    if (status != backend::Swapchain::Status::kTimeout || !spare) return status != backend::Swapchain::Status::kTimeout;
    std::lock_guard<std::mutex> hold(lock_);
    return !handed_.empty();
  });
  if (answered || spare) return status;
  if (device_->lost()) return backend::Swapchain::Status::kFailed;
  image_lost("for the next picture", since(begin), last_shown_);
  return backend::Swapchain::Status::kTimeout;
}

void Presenter::image_lost(const char* what, double ms, uint64_t point) {
  const backend::Surface::State window = surface_->state();
  const bool there = window_there();
  uint32_t held = 0, ahead = 0, standing = 0, again = 0;
  uint64_t lost = 0;
  bool told = false;
  {
    std::lock_guard<std::mutex> hold(lock_);
    held = held_, ahead = uint32_t(ahead_.size()), standing = uint32_t(handed_.size());
    again_ = stats_.images_lost && stats_.presented - shown_at_loss_ <= swapchain_.images.size() + 1 ? again_ + 1 : 0;
    again = again_;
    shown_at_loss_ = stats_.presented;
    lost = ++stats_.images_lost;
    // The first three in a row, then the 5th, the 9th, the 17th and so on.
    told = there ? again < kAtOnceAgain || !(again & (again - 1)) : !away_told_;
    auto pause = std::chrono::milliseconds(0);
    if (!there) pause = kAwayAgain;
    else if (again > kAtOnceAgain) pause = std::min(kLongestAgain, kPauseAgain * (1 << std::min(again - kAtOnceAgain - 1, 4u)));
    next_chain_ = Clock::now() + pause;
    away_ = !there;
    away_told_ = !there;
  }
  char state[160] = "the window's state is not known";
  if (window.known)
    std::snprintf(state, sizeof(state), "the window is %ux%u, %s%s, %s, %s at its middle", window.width, window.height,
                  !window.shown ? "hidden" : window.minimized ? "minimised" : "shown",
                  window.away ? " on a desktop that the screen does not show" : "",
                  window.front ? "in front" : "not in front", window.covered ? "covered" : "free");
  if (told)
    backend::log(there ? 2 : 0, "the window gave no image %s for %.0f ms: the game goes on without, and %s (%llu so far, %u in "
               "a row). Present mode %d (V-Sync %d, wanted \"%s\"), %ux%u, %zu images: %u held, %u of them for "
               "later, %u pictures not shown yet, %llu shown; %s; the card: %llu is the picture's point, %llu was given last; %s",
               what, ms, there ? "the swap chain is made again"
                               : "nobody can see the window, so it gets no picture until somebody does",
               (unsigned long long)lost, again + 1, int(swapchain_.mode), vsync_.load(), applied_.c_str(),
               swapchain_.extent.width, swapchain_.extent.height, swapchain_.images.size(), held, ahead, standing,
               (unsigned long long)stats_.presented, state, (unsigned long long)point,
               (unsigned long long)device_->graphics.mark(), device_->presenter.valid() ? "a queue of its own shows"
                                                                                       : "one queue draws and shows");
  // Our own wait lasted as long as it should, and still no image. The driver's way has no end when an image never comes, so
  // it is taken only on a PC whose driver was caught with a wait that ends early.
  if (there && again + 1 >= kDriversWay && swapchain_.by_fence() && swapchain_.ends_early() && image_fence_.exchange(false)) {
    backend::log(1, "%u images in a row did not come, and the driver's wait for them ends early: from now on the driver tells the card "
                 "when one is free, as with BF_RENDER_IMAGE_FENCE=0", again + 1);
    std::lock_guard<std::mutex> hold(lock_);
    next_chain_ = Clock::now();
  }
  // A window that nobody can see may well hold its images, and says nothing about the mode.
  if (there && lost_.note(std::chrono::duration<double>(Clock::now().time_since_epoch()).count())) {
    avoided_.push_back(swapchain_.mode);
    avoided_at_ = Clock::now();
  }
}

void Presenter::wait_until_done(InFlight& frame) {
  device_->graphics.wait(frame.point);
  // It counts as done when its picture is in the window's image, as when it was drawn there: else the game would run ahead of
  // a screen that takes no more pictures, and what a player does would be seen later.
  if (const uint64_t copy = std::exchange(frame.copy, 0)) {
    std::unique_lock<std::mutex> hold(lock_);
    const bool given = ready_.wait_for(hold, kCopyWait, [&] { return copies_given_ >= copy; });
    const uint64_t point = copy_points_[copy % copy_points_.size()];
    hold.unlock();
    if (given && point) copy_queue_->wait(point, uint64_t(std::chrono::nanoseconds(kCopyWait).count()));
  }
}

bool Presenter::image_late() {
  if (!device_ || !in_order() || config_.copy_all) return false;
  backend::Swapchain::Frame next;
  {
    std::lock_guard<std::mutex> hold(lock_);
    if (ahead_.empty()) return false;
    next = ahead_.front();
  }
  return swapchain_.arrives(next, 0) == backend::Swapchain::Arrival::kLate;
}

void Presenter::wait_first(std::chrono::microseconds soon) {
  backend::Swapchain::Frame next;
  {
    std::lock_guard<std::mutex> hold(lock_);
    if (ahead_.empty()) return;
    next = ahead_.front();
  }
  const auto begun = Clock::now();
  // As behind the submit of this frame, which is one more.
  if (const uint64_t behind = frames_in_flight(frame_count_ + 1, last_read_, read_depth_); points_.size() >= behind)
    wait_until_done(points_[points_.size() - behind]);
  const double done = since(begun);
  const std::chrono::nanoseconds most = paced() ? std::chrono::nanoseconds(kCopyWait) : std::chrono::nanoseconds(soon);
  const bool there = swapchain_.arrives(next, uint64_t(most.count())) == backend::Swapchain::Arrival::kThere;
  std::lock_guard<std::mutex> hold(lock_);
  ++stats_.first;
  stats_.first_there += there;
  stats_.first_done_ms += done;
  stats_.first_image_ms += since(begun) - done;
}

double Presenter::wait_for_frames_in_flight() {
  // The GPU has done the frame so many back before the next one is begun.
  const uint64_t behind = frames_in_flight(frame_count_, last_read_, read_depth_);
  stats_.closer += behind < kMaxFramesInFlight;
  if (points_.size() <= behind) return 0.0;
  const auto start = Clock::now();
  wait_until_done(points_[points_.size() - 1 - behind]);
  const double ms = since(start);
  stats_.waited_ms += ms;
  return ms;
}

double Presenter::present(uint64_t point) {
  if (!device_) return 0.0;
  submitted(point);
  show_oldest(ShowWhen::kAtOnce);
  return wait_for_frames_in_flight();
}

// The frame rate in the log counts what is drawn, and a player sees what is shown: 59 a second and 1 (31 December 2026).
void Presenter::tell_shown() {
  const double ms = since(looked_shown_);
  if (ms < std::chrono::duration<double, std::milli>(kLookShown).count()) return;
  uint64_t shown = 0, lost = 0;
  {
    std::lock_guard<std::mutex> hold(lock_);
    shown = stats_.presented, lost = stats_.images_lost;
  }
  const uint64_t frames = frame_count_ - frames_then_, seen = shown - shown_then_;
  // One look that spans a stop, or the first one, says nothing.
  if (ms < 15000.0 && told_shown_ < kTellShown && seen * 10 < frames * 9 && window_there()) {
    ++told_shown_;
    backend::log(1, "the window got %llu of %llu frames in %.1f s, %.1f pictures a second: %llu images did not come meanwhile",
                 (unsigned long long)seen, (unsigned long long)frames, ms / 1000.0, double(seen) * 1000.0 / ms,
                 (unsigned long long)(lost - lost_then_));
  }
  looked_shown_ = Clock::now();
  frames_then_ = frame_count_, shown_then_ = shown, lost_then_ = lost;
}

void Presenter::frame_done(uint64_t point) {
  ++frame_count_;
  tell_shown();
  points_.push_back({point, acquired_ && own_ ? ++copies_ : 0});
  if (points_.size() > kMaxFramesInFlight + 1) points_.erase(points_.begin());
}

bool Presenter::seen_within(uint64_t number, std::chrono::milliseconds patience) {
  std::shared_lock<std::shared_mutex> with(seen_lock_);
  return swapchain_.wait_until_seen(number, uint64_t(std::chrono::nanoseconds(patience).count()));
}

void Presenter::submitted(uint64_t point, uint64_t number, uint64_t early) {
  frame_done(point);
  if (!acquired_) return;
  acquired_ = false;
  std::lock_guard<std::mutex> hold(lock_);
  if (own_) own_->point = point;
  handed_.push_back({frame_, point, number, early, own_, own_ ? copies_ : 0});
  own_ = nullptr;
}

void Presenter::copy_given(const Handed& picture) {
  if (!picture.drawn) return;
  {
    std::lock_guard<std::mutex> hold(lock_);
    copies_given_ = picture.copy;
    copy_points_[picture.copy % copy_points_.size()] = picture.drawn->copied;
  }
  ready_.notify_all();
}

bool Presenter::copy_to_window(const Handed& picture) {
  if (!picture.point) return false;  // it was never drawn
  const VkCommandBuffer cmd = copy_pool_.begin();
  if (!cmd) return false;
  const auto& fn = device_->fn;
  Drawn& from = *picture.drawn;
  VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.image = picture.frame.image;
  barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  const auto move = [&](VkImageLayout to, VkAccessFlags access, VkPipelineStageFlags stages) {
    barrier.newLayout = to;
    barrier.dstAccessMask = access;
    fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, stages, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    barrier.oldLayout = to;
    barrier.srcAccessMask = access & VK_ACCESS_TRANSFER_WRITE_BIT;
  };
  move(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
  VkImageCopy copy{};
  copy.srcSubresource = copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.extent = from.image.extent;
  fn.vkCmdCopyImage(cmd, from.image.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, picture.frame.image,
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
  if (from.copy_to) {
    move(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    VkBufferImageCopy read{};
    read.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    read.imageExtent = from.image.extent;
    fn.vkCmdCopyImageToBuffer(cmd, picture.frame.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, from.copy_to, 1, &read);
  }
  move(VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, 0, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
  // On the graphics queue its order is enough.
  const backend::Queue::Wait wait = device_->graphics.after(picture.point, VK_PIPELINE_STAGE_TRANSFER_BIT);
  from.copied = copy_pool_.submit(cmd, &wait, copy_queue_ == &device_->graphics ? 0 : 1, &picture.frame.ready, 1);
  return from.copied != 0;
}

Clock::time_point Presenter::show() { return show_oldest(paced() ? ShowWhen::kAtOnce : show_when_.load()); }

Clock::time_point Presenter::show_oldest(ShowWhen when) {
  if (!device_) return Clock::now();
  Handed oldest;
  {
    std::lock_guard<std::mutex> hold(lock_);
    if (handed_.empty()) return Clock::now();
    oldest = handed_.front();
    showing_ = true;
  }
  if (!image_there(oldest)) {
    copy_given(oldest);
    // Nothing of this swap chain is shown any more. What the thread that draws has begun with it comes here too.
    {
      std::lock_guard<std::mutex> hold(lock_);
      if (oldest.drawn) oldest.drawn->held = false;
      handed_.erase(handed_.begin());
      held_ -= 1 + uint32_t(ahead_.size());
      ahead_.clear();
      changed_ = broken_ = gone_ = true;
      showing_ = false;
    }
    ready_.notify_all();
    return Clock::now();
  }
  double done_ms = 0.0;
  if (const uint64_t until = when == ShowWhen::kAtOnce ? 0 : when == ShowWhen::kDone ? oldest.point : oldest.early) {
    const auto begin = Clock::now();
    device_->graphics.wait(until);
    done_ms = since(begin);
  }
  const auto begin = Clock::now();
  backend::Swapchain::Status status = backend::Swapchain::Status::kFailed;
  const bool written = !oldest.drawn || copy_to_window(oldest);
  copy_given(oldest);
  if (written)
    status = swapchain_.present(oldest.frame, oldest.point, oldest.number, oldest.drawn && copy_queue_ == &device_->present_queue());
  const auto end = Clock::now();
  {
    std::lock_guard<std::mutex> hold(lock_);
    stats_.done_ms += done_ms;
    stats_.present_ms += std::chrono::duration<double, std::milli>(end - begin).count();
    if (oldest.drawn) {
      oldest.drawn->held = false;
      stats_.copied += oldest.drawn->copied != 0;
    }
    handed_.erase(handed_.begin());
    --held_;
    if (status == backend::Swapchain::Status::kOutOfDate || status == backend::Swapchain::Status::kSuboptimal) {
      ++stats_.out_of_date;
      changed_ = true;
    } else if (status != backend::Swapchain::Status::kOk) {
      ++stats_.failures;
      changed_ = broken_ = true;
    } else {
      ++stats_.presented;
      tries_ = 0;
      last_shown_ = oldest.point;
      if (again_ && stats_.presented - shown_at_loss_ > swapchain_.images.size() + 1) again_ = 0;
    }
  }
  // With two images held the next picture's submit could wait for its word while this one is shown.
  const bool a_word = swapchain_.by_fence() && !in_order();
  acquire_next(when == ShowWhen::kAtOnce || a_word ? 1 : 2);
  {
    std::lock_guard<std::mutex> hold(lock_);
    showing_ = false;
  }
  ready_.notify_all();
  return end;
}

void Presenter::acquire_next(uint32_t held) {
  for (;;) {
    bool spare = false;
    {
      std::lock_guard<std::mutex> hold(lock_);
      if (!config_.acquire_ahead || held_ >= held || changed_ || !swapchain_.made()) return;
      spare = held_ > 0;
    }
    backend::Swapchain::Frame next;
    const auto begin = Clock::now();
    const backend::Swapchain::Status status = acquire(next, spare, false);
    const bool there = status == backend::Swapchain::Status::kOk || status == backend::Swapchain::Status::kSuboptimal;
    {
      std::lock_guard<std::mutex> hold(lock_);
      stats_.acquire_ms += since(begin);
      if (there) {
        ahead_.push_back(next);
        ++held_;
      } else if (status == backend::Swapchain::Status::kTimeout && spare) {
        // It is asked for again after the next picture.
      } else if (status == backend::Swapchain::Status::kOutOfDate) {
        // The next begin that finds none held makes the swap chain again and acquires.
        ++stats_.out_of_date;
        changed_ = true;
      } else {
        ++stats_.failures;
        changed_ = broken_ = true;
      }
    }
    ready_.notify_all();
    if (!there) return;
  }
}

double Presenter::hidden(uint64_t point) {
  if (!device_) return 0.0;
  ++stats_.hidden;
  frame_done(point);
  return wait_for_frames_in_flight();
}

}  // namespace bf::render::present
