// Our present on the window (task T-0210, docs/renderer-feature-present.md): the swap chain (T-0153's), its present
// mode from Reborn's V-Sync and native_x_renderer_present_mode (D106, D107), its size from the window, and at most two
// frames in flight. NativeXRenderer's Device::CreateSwapChain, Present, ApplyPresentMode, UpdateSize and
// WaitForFramesInFlight (device.cpp; MIT, Copyright (c) 2026 Gustavo Garcia), with DiligentCore's choice of the mode
// (rules.h pick_present_mode).
//
// A frame: begin (acquire an image; its target for the chain and the overlay, in
// VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL), the caller records and submits with `waits` and `signals`, then present
// with the submit's point. Present shows the image, makes the swap chain again when the wanted mode changed, and waits
// until the GPU has done the frame two back, or the one before while the game reads back what was drawn (D630).
//
// Not here: NativeXRenderer's frame images for present with swaps (D86; native_x_renderer_present_with_swaps is false
// in 0.4.8) and its frame generation (off in 0.4.8).
//
// An image that the window never gives back stops nothing (`image_fence`, ours): the picture is dropped after
// `image_patience`, and the swap chain made again.
//
// Host C++20 with the Vulkan headers. Nothing of ReXGlue, NativeXRenderer or DiligentCore. One thread at a time, but
// set_vsync from any. A caller may let another thread show the image (submitted, show).
#pragma once
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <vector>

#include "../../../backend/backend.h"
#include "passes.h"
#include "rules.h"

namespace bf::render::present {

// Windows: when pictures without V-Sync go through DXGI by our own way (../../../backend/dxgi.h), which Auto HDR needs. By
// itself on a screen with HDR, with NVIDIA's driver alone: what other drivers do there nobody has seen yet.
enum class DxgiUse : uint8_t { kNever, kNvidiaHdr, kHdr, kAlways };

struct PresenterConfig {
  std::string present_mode;    // native_x_renderer_present_mode
  // Linux (Device::VsyncMailbox), without forced V-Sync: V-Sync is MAILBOX, which tears no picture either. With FIFO Mesa
  // waits inside the present until the desktop wants a frame, and it wants none of a window that nobody sees: the queue is
  // held meanwhile, and the game stands (test/unseen_wayland.cpp).
  bool vsync_mailbox = false;
  uint32_t images = 3;         // NativeXRenderer's BufferCount
  // The next image acquired right after a present, as DiligentCore's SwapChainVkImpl::Present does (AcquireNextImage
  // after QueuePresent), so that the frame's submit seldom waits on the GPU for the image. Off: acquired in begin.
  // On Wake Island in the game it took the frame's submit from 12.8 to 10.0 ms on the GPU, on average (T-0210's doc).
  bool acquire_ahead = true;
  // When `show` gives a picture to the driver (rules.h). Anything but at once is for a caller that shows on a thread of
  // its own, and has no effect with V-Sync. The next image but one is then acquired after each present, so that the
  // thread that draws has one at hand.
  ShowWhen show_when = ShowWhen::kAtOnce;
  bool sleep_for_image = true;  // backend::SwapchainConfig::sleep_for_image
  bool image_fence = true;      // backend::SwapchainConfig::image_fence
  DxgiUse dxgi = DxgiUse::kNvidiaHdr;
  // How long an image may take from the moment when the card is through with all that was drawn before it. Not less than a
  // window manager may stand on a PC that is full of work.
  std::chrono::milliseconds image_patience{2000};
  // image_fence: nothing is handed to the card that waits for a word of this program (docs/r2d/core.md, "Nothing waits for a
  // word"). A picture whose image is not there yet when its last pass begins is drawn into one of our own. Whoever shows
  // waits for the image, and a small copy of the same format writes it, in a submit of its own on the queue that shows. So
  // the thread that draws waits for the window nowhere but in wait_for_frames_in_flight. It needs `allocator`, and at most
  // one picture more than the window has images. Where none is to be had, that thread waits for the image itself, with an
  // end. Off, the way before: the frame's submit waits on the card until the program says that the image is there.
  bool in_order = true;
  bool copy_all = false;  // in_order: every picture is copied, for a test and to measure
  backend::Allocator* allocator = nullptr;  // for the pictures; it outlives the presenter
  // Whether the window can be seen: not while it is hidden, minimized or wholly covered. A desktop may hold back the images
  // of a window that nobody sees for as long as that lasts (Wayland), which is no fault. Null: the window is asked, which
  // Windows alone answers. Any thread.
  std::function<bool()> window_there;
};

class Presenter {
 public:
  Presenter() = default;
  Presenter(const Presenter&) = delete;
  Presenter& operator=(const Presenter&) = delete;
  ~Presenter() { destroy(); }

  // `device` was made with `surface` (DeviceConfig::surface). `width` and `height` are the window's client size.
  bool create(backend::Device& device, backend::Surface& surface, uint32_t width, uint32_t height,
              const PresenterConfig& config, std::string* error);
  void destroy();

  // Reborn's SetVsync (0 off, 1 on); -1 before any call. Any thread.
  void set_vsync(int vsync) { vsync_.store(vsync); }
  // PresenterConfig::show_when from the next picture on. Any thread.
  void set_show_when(ShowWhen when) { show_when_.store(when); }
  // Whether the frame that ends now should submit what it drew before it records the present's own commands, and tell
  // `submitted` the point (ShowWhen). `behind`: the card still works at an earlier submit.
  bool wants_early_submit(bool behind) const { return !paced() && early_submit(show_when_.load(), behind); }
  // PresenterConfig::image_fence from the next swap chain on, which is made with the next picture. Any thread.
  void set_image_fence(bool on) { image_fence_.store(on); }
  // PresenterConfig::in_order from the next picture on. Any thread.
  void set_in_order(bool on) { in_order_.store(on); }
  // Frame generation's V-Sync (Device::ForceVsync).
  void set_force_vsync(bool on);
  // Whether a compute pass wants to write the window's images itself (Chain::wants_storage). The swap chain is made again
  // with VK_IMAGE_USAGE_STORAGE_BIT when it changes, and `begin` gives the image in PassTarget::storage where the window
  // takes that. Before `create` too. Not asked for without need: older cards of AMD and Intel's do not compress such an
  // image.
  void set_storage(bool wanted) { storage_ = wanted; }

  // The window's client size now. False when it is zero (minimized): the frame is not shown (FinishHiddenFrame).
  // With an image acquired ahead, a new size is taken after that image is shown: this frame keeps the old size.
  bool update_size(uint32_t width, uint32_t height);
  // Whether `begin` need not wait: an image is there, or the thread that shows is through with every picture that it
  // got. Waits for that so long at most.
  bool ready_within(std::chrono::milliseconds patience);
  // in_order: the image of the next picture is not there yet, so that it would be copied. Then the caller hands over what it has
  // drawn and calls wait_first: the thread waits now for what it waits for behind the picture's last submit anyway, which is
  // the frame two back, and with V-Sync the image itself. Nearly always the image has come by then, the last pass draws into it,
  // and there is no copy. `soon`: so long at most for an image that comes a moment later, without V-Sync.
  bool image_late();
  void wait_first(std::chrono::microseconds soon);
  // Takes the next image and records its move to VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL into `cmd`. False when there
  // is none this frame (minimized, a swap chain made again).
  bool begin(VkCommandBuffer cmd, PassTarget& target);
  // Records the image's move to VK_IMAGE_LAYOUT_PRESENT_SRC_KHR into `cmd`, after the frame's passes. With
  // `copy_to`, the image is copied into that buffer first (a picture of the frame: rows of width x 4 bytes). Of a picture
  // that is copied to the window (in_order) it is the image after that, and the buffer is filled once the device is idle.
  void end(VkCommandBuffer cmd, VkBuffer copy_to = VK_NULL_HANDLE);
  // The submit of the frame waits for `wait` and signals `signal`.
  backend::Queue::Wait wait();
  // The image behind `begin`'s target, until `end`. VK_IMAGE_USAGE_TRANSFER_DST_BIT where the window takes that.
  VkImage target_image() const { return own_ ? own_->image.handle : frame_.image; }
  VkSemaphore signal() const { return own_ ? VkSemaphore(VK_NULL_HANDLE) : frame_.ready; }  // null: none (in_order)
  // Presents the image after the submit with `point`, applies a change of the wanted mode, then waits for the frame
  // two back. Returns the time waited in milliseconds.
  double present(uint64_t point);
  // The same in parts, for a caller that lets another thread show the image and goes on: `submitted`, then `show` on
  // that thread, once for each, which also acquires the next image and says when the driver's present was through. The
  // caller goes on with the next frame once ready_within says so. The wait stays the caller's, so it is never further
  // ahead of the GPU. `early`: the point of the submit before, which has all but the present's own commands, or 0.
  void submitted(uint64_t point, uint64_t number = 0, uint64_t early = 0);
  std::chrono::steady_clock::time_point show();
  // Waits until the screen shows the picture with that number of `submitted`, or a later one, but no longer than
  // `patience`. False when the time is over first or the driver does not tell. Any thread.
  bool seen_within(uint64_t number, std::chrono::milliseconds patience);
  // Whether the driver tells it (Swapchain::tells). Any thread.
  bool tells() const { return tells_.load(std::memory_order_relaxed); }
  double wait_for_frames_in_flight();
  // The frame that is drawn now holds a picture that the game reads and waits for (D630). `depth`: how many frames the
  // GPU may be behind until kReadBackFrames after it.
  void note_read_back(uint64_t depth) {
    last_read_ = frame_count_ + 1;
    read_depth_ = depth;
  }
  // The present mode holds the frames to the screen's rate (V-Sync). To begin a frame before the last one is shown
  // would then only make it older when it is seen.
  bool paced() const {
    return swapchain_.mode == VK_PRESENT_MODE_FIFO_KHR || swapchain_.mode == VK_PRESENT_MODE_FIFO_RELAXED_KHR;
  }
  // A frame that was not shown still counts for the frames in flight (FinishHiddenFrame).
  double hidden(uint64_t point);

  const backend::Swapchain& swapchain() const { return swapchain_; }
  VkPresentModeKHR mode() const { return swapchain_.mode; }
  const std::string& applied_mode() const { return applied_; }
  uint64_t frames() const { return frame_count_; }

  struct Stats {
    uint64_t presented = 0, hidden = 0, rebuilt = 0, mode_changes = 0, out_of_date = 0, failures = 0;
    uint64_t rescues = 0;  // the tries to make everything on the window again from nothing
    double ended_ms = 0.0;  // the longest time that the driver took for the end of a swap chain in such a try
    uint64_t ahead = 0;  // frames drawn into an image acquired ahead
    uint64_t closer = 0;  // frames after which the GPU was held closer behind (note_read_back)
    // image_fence: the pictures that had to wait for their image before they were shown, and so long in all; and the
    // images that never came.
    uint64_t images_late = 0, images_lost = 0;
    double image_ms = 0.0;
    // in_order: the pictures copied to the window since their image was not there yet, and those for whose image the thread
    // that draws waited itself, since there was no picture of our own.
    uint64_t copied = 0, not_copied = 0;
    // wait_first: the pictures, those whose image had come then, and the time until the frame two back was done and until the
    // image had come or not.
    uint64_t first = 0, first_there = 0;
    double first_done_ms = 0.0, first_image_ms = 0.0;
    double waited_ms = 0.0;
    // What `show` did: the next images taken, the waits for the card (show_when), the presents.
    double acquire_ms = 0.0, done_ms = 0.0, present_ms = 0.0;
  };
  const Stats& stats() const { return stats_; }
  // The submits that had to wait for their image (Swapchain::wait).
  uint64_t image_waits() { return swapchain_.image_waits(); }
  // The images acquired and not shown yet.
  uint32_t held() {
    std::lock_guard<std::mutex> hold(lock_);
    return held_;
  }

 private:
  // The swap chain made again from nothing with the wanted mode (CreateSwapChain).
  bool make(std::string* error);
  // The same when something of it changed: the size, the mode, or the window takes it no longer. In `begin`, when no
  // image is held and nobody shows.
  bool make_again();
  // The same when the driver refused a call: the window's surface is made anew too, since one that is lost stays lost
  // (a monitor that goes, another session, another program's layer in between). What fails is tried again after a while.
  bool rescue();
  // The oldest picture that was submitted.
  std::chrono::steady_clock::time_point show_oldest(ShowWhen when);
  // acquire_ahead: the next images, until so many are held that are not shown yet.
  void acquire_next(uint32_t held);
  // image_fence: Swapchain::acquire that gives up as `image_there` does. `spare`: an image is held already, so nothing is
  // wrong when this one does not come (a window may hold the last picture until there is a newer one), and a picture that
  // stands to be shown goes first. `draws`: the thread that draws asks, so the game stands meanwhile.
  backend::Swapchain::Status acquire(backend::Swapchain::Frame& out, bool spare, bool draws);
  void frame_done(uint64_t point);
  // A line in the log where the window got clearly fewer pictures than were drawn.
  void tell_shown();
  std::chrono::steady_clock::time_point looked_shown_{};
  uint64_t frames_then_ = 0, shown_then_ = 0, lost_then_ = 0;
  uint32_t told_shown_ = 0;

  // in_order: a picture that a frame draws, until it is in the window's image.
  struct Drawn {
    backend::Image image;
    VkImageView view = VK_NULL_HANDLE;
    VkImageUsageFlags usage = 0;
    uint64_t point = 0;            // the graphics queue has drawn it
    uint64_t copied = 0;           // copy_queue_ has copied it
    VkBuffer copy_to = VK_NULL_HANDLE;
    bool held = false;             // from `begin` until show_oldest is through with it; under lock_
  };
  bool in_order() const { return copy_queue_ && in_order_.load() && swapchain_.by_fence(); }
  // Whether the frame may draw into frame_ itself, or has own_. False: there is no image, and nothing is shown.
  bool place_to_draw();
  // One that nobody uses, as the swap chain is now. Null: none is free, or there is no memory.
  Drawn* take_drawn();
  bool make_drawn(Drawn& out);
  void end_drawn(Drawn& drawn);
  struct Handed {
    backend::Swapchain::Frame frame;
    uint64_t point = 0, number = 0, early = 0;
    Drawn* drawn = nullptr;
    uint64_t copy = 0;  // the how manieth of those with `drawn`
  };
  // image_fence: whether the window gave the image of that picture, which is waited for with an end. When it does not,
  // the picture must not be shown, and the swap chain is broken_.
  bool image_there(const Handed& picture);
  // in_order: the picture into its image, which is there. False when the driver takes no such submit.
  bool copy_to_window(const Handed& picture);
  // Waits, with `look` for a part of the time, until that is true. False when the device is lost, or the card has been
  // through with everything up to `point` for so long: an eighth of image_patience where nobody sees the window.
  bool within_patience(uint64_t point, std::chrono::milliseconds patience,
                       const std::function<bool(std::chrono::nanoseconds)>& look);
  uint32_t again() {
    std::lock_guard<std::mutex> hold(lock_);
    return again_;
  }
  void image_lost(const char* what, double ms, uint64_t point);
  bool window_there() const { return config_.window_there ? config_.window_there() : surface_->state().there(); }
  // After an image that never came: whether a new swap chain is worth a try by now.
  bool may_try_again();

  backend::Device* device_ = nullptr;
  backend::Surface* surface_ = nullptr;
  PresenterConfig config_;
  // While somebody shows it is that thread's, and else the caller's.
  backend::Swapchain swapchain_;
  std::shared_mutex seen_lock_;  // shared by all who wait in seen_within, held alone while the swap chain is made or destroyed
  std::atomic<bool> tells_{false};
  std::atomic<int> vsync_{-1};
  std::atomic<ShowWhen> show_when_{ShowWhen::kAtOnce};
  std::atomic<bool> image_fence_{true}, in_order_{true};
  bool applied_fence_ = true;
  // Whether the swap chain was made for something else than what is wanted by now.
  bool other_wanted() const {
    return wanted_present_mode(vsync_.load(), force_vsync_, config_.present_mode) != applied_ ||
           storage_ != applied_storage_ || image_fence_.load() != applied_fence_ ||
           (dxgi_wanted_ != applied_dxgi_ && !paced());
  }
  // Once a second, and `now`: whether the pictures shall go through DXGI (DxgiUse). HDR can be switched while the game runs,
  // and the window can be moved to another screen.
  void look_at_screen(bool now);
  std::chrono::steady_clock::time_point looked_at_screen_{};
  bool dxgi_wanted_ = false, applied_dxgi_ = false;
  bool force_vsync_ = false;
  std::string applied_;  // the wanted mode the swap chain was made with
  bool storage_ = false, applied_storage_ = false;  // set_storage, and what the swap chain was made with
  uint32_t width_ = 0, height_ = 0;
  backend::Swapchain::Frame frame_;
  bool acquired_ = false;
  // Its copy is with the driver, or never will be: wait_for_frames_in_flight goes on.
  void copy_given(const Handed& picture);
  backend::Queue* copy_queue_ = nullptr;  // in_order: the one that shows, or the graphics queue where that cannot copy
  backend::CommandPool copy_pool_;        // of who shows
  std::vector<std::unique_ptr<Drawn>> drawn_;
  Drawn* own_ = nullptr;  // this frame's
  uint64_t copies_ = 0;       // asked for so far
  uint64_t copies_given_ = 0;  // under lock_
  std::array<uint64_t, 8> copy_points_{};  // of copy_queue_, for the last of them; under lock_

  std::mutex lock_;  // of all down to stats_
  std::condition_variable ready_;
  std::vector<Handed> handed_;       // submitted and not shown yet, the oldest first
  bool showing_ = false;
  std::vector<backend::Swapchain::Frame> ahead_;  // acquire_ahead: the next images, the oldest first
  bool gone_ = false;  // an image never came: no picture of this swap chain is shown any more
  uint32_t held_ = 0;                // images acquired and not shown yet
  bool changed_ = false;             // the swap chain is made again once no image of it is held
  bool broken_ = false;              // and the surface with it (rescue)
  // Images that never came with no more pictures between them than a swap chain has at once: the new one did not help. At
  // first it is tried again at once, and another present mode. Then in peace: it may be a desktop that holds the images of
  // a window that nobody sees and tells nobody.
  uint32_t again_ = 0;
  uint64_t shown_at_loss_ = 0;                          // Stats::presented then
  bool away_ = false, away_told_ = false;               // lost while nobody could see the window
  std::chrono::steady_clock::time_point next_chain_{};  // no new swap chain before that
  Stats stats_;

  struct InFlight {
    uint64_t point = 0, copy = 0;  // Handed's
  };
  void wait_until_done(InFlight& frame);
  std::vector<InFlight> points_;  // of the frames, the last kMaxFramesInFlight + 1
  uint64_t frame_count_ = 0;
  uint64_t last_read_ = 0, read_depth_ = 0;  // note_read_back
  uint32_t tries_ = 0;                       // rescues since a picture was shown
  std::chrono::steady_clock::time_point broke_{}, next_try_{};

  uint64_t last_shown_ = 0;  // the point of the last picture that the driver got
  LostImages lost_;
  std::vector<VkPresentModeKHR> avoided_;
  std::chrono::steady_clock::time_point avoided_at_{};
};

}  // namespace bf::render::present
