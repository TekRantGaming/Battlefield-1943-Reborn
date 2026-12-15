// NativeXRenderer - the host device: DiligentCore (Vulkan), its immediate context, and a swap chain on the
// game's window (internal).

#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

#include "DeviceContext.h"
#include "Fence.h"
#include "RefCntAutoPtr.hpp"
#include "RenderDevice.h"
#include "SwapChain.h"
#include "recorder.h"

#include <native_x_renderer/native_x_renderer.h>

namespace native_x_renderer {

// D135: the pipeline compilation threads (DiligentCore's pool) register themselves; below normal priority once the
// stored pipelines are made, so the game's threads come first in play.
void RegisterCompileThread();
void SetCompileThreadsLow(bool low);
// D266: while a draw waits for its pipeline in play, the threads run at normal priority (until the frame ends).
void SetCompileThreadsBoost(bool boost);
// SDK v0.11 quit: the pipelines still waiting in the compilation pool taken off it (they never start; those running
// finish). The renderer's static objects are destroyed after the game window closed, and each pipeline waited for its
// own compilation first: a quit while the stored pipelines compiled (a first start, every start after an update)
// kept the process for the rest of the compilation (16 s on a 4070 Ti PC, about 50 s on the ROG Ally). Returns how
// many were taken off. Call once the game is leaving: no pipeline compiles after it.
uint32_t CancelQueuedCompiles();

// The most of a storage buffer one binding may cover (Vulkan's maxStorageBufferRange): the guest memory mirror is
// bound whole where it is 512 MB or more, else split (shaders.cpp, guest_memory.h). Mesa's lavapipe: 128 MB.
uint32_t MaxStorageBufferRange(Diligent::IRenderDevice* device);
// Whether the device has shaderClipDistance (enabled by DiligentCore where supported: diligent_patches/0013).
bool ClipDistanceSupported(Diligent::IRenderDevice* device);
// D404: whether the device keeps NaN, infinity and signed zero intact in 32-bit float shaders when asked
// (shaderSignedZeroInfNanPreserveFloat32), so the translated shaders ask for it.
bool FloatPreserveSupported(Diligent::IRenderDevice* device);
// Rendering plan stage 1b/4: a saved Vulkan pipeline cache's verdict for this device, from its header: "this card and
// driver", or why it is not used (another card's, another driver's, damaged).
const char* PipelineCacheVerdict(Diligent::IRenderDevice* device, const std::vector<uint8_t>& blob);
// Rendering plan stage 3 D2 (D402): this card and driver as one line (vendor:device, driver version, the driver's
// pipeline cache UUID), the failed pipeline list's header: a new driver tries those pipelines again.
std::string DriverKey(Diligent::IRenderDevice* device);

#if !defined(_WIN32)
// The game window on Linux (renderer.cpp fills it from the SDK's SDL window): Wayland's display and surface, or X11's
// display and window id, and the window's size in pixels as the SDK last saw it.
struct HostWindow {
  void* display = nullptr;          // wl_display* (Wayland) or Display* (X11)
  void* wayland_surface = nullptr;  // wl_surface*
  uint32_t x11_window = 0;
  void* metal_view = nullptr;  // macOS: SDL_MetalView, an NSView whose layer is a CAMetalLayer (MoltenVK draws to it)
  uint32_t (*pixel_size)(bool height) = nullptr;
  // D159: the window's real size when the SDK's is out of date (an X11 surface keeps its own size): the SDK is told.
  void (*real_pixel_size)(uint32_t width, uint32_t height) = nullptr;
};
#endif

class Device {
 public:
  // Creates the Vulkan device and a swap chain on the window (HWND on Windows, a HostWindow* on Linux). Logs and
  // returns false on failure. `half_precision`: the device's 16-bit float shaders enabled where the GPU has them, for
  // AMD's FSR 3.1, which picks its 16-bit shaders by what the GPU supports (D116).
  bool Create(void* native_window, bool half_precision = false);

  Diligent::IRenderDevice* device() const { return device_; }
  Diligent::IDeviceContext* context() { return recorder_.context(); }
  Recorder& recorder() { return recorder_; }
  // Asked for again at each use: after a failure the swap chain is a new one (RebuildSwapChain).
  Diligent::ISwapChain* swap_chain() const { return swap_chain_; }
  // The image to draw the frame into (the swap chain's current one, acquired if need be). If the swap chain fails
  // while getting it, it is made again first (RebuildSwapChain). Ask for it before the swap chain's description: a
  // new swap chain replaces the old one's.
  Diligent::ITextureView* BackBuffer();

  // Follows the window's client size. Returns false while the window has no area (minimized): skip
  // the frame then.
  bool UpdateSize();

  // Presents without waiting for vertical sync: the game paces itself (its present interval and the
  // SDK's vblank), and a second wait here would halve the frame rate. Then waits until the GPU has
  // finished the frame kMaxFramesInFlight frames back: without vertical sync DiligentCore's swap chain
  // (mailbox) never blocks, and a GPU slower than the game would fall further behind every frame, until
  // DiligentCore's dynamic heap fills up. Returns the time waited, in milliseconds.
  // The present modes are native_x_renderer_present_mode's (D106, D107: V-Sync is FIFO, which waits for the
  // display; the SDK's vblank_follows_display keeps the game from running ahead of it).
  // `submit_ms`: with NXR_PRESENT_SPLIT=1 (a diagnosis aid), the frame is submitted before the swap chain's Present
  // and this is how long the submit took; 0 otherwise.
  double Present(double* submit_ms = nullptr);

  // Ends a frame that is not shown, while the window has no area (minimized: Alt+Tab from exclusive fullscreen): its
  // work submitted and the frame finished as Present does, so DiligentCore releases the frame's dynamic memory and
  // stale resources, then the same wait for the GPU (D125). Returns the time waited, in milliseconds.
  double FinishHiddenFrame();

  // At the program's end, while the window still exists: the GPU's work finished and the swap chain released (its
  // surface is the window's). Nothing may present after it. On Linux the surface talks to the window's X connection,
  // which the UI system closes with the window: released only by the device's static destructor after that, xcb
  // aborted the exit ("buffer overflow detected", a SIGABRT and a core of many GB; the port's Linux client, 25 Nov 2026).
  void ReleaseSwapChain();

  static constexpr uint64_t kMaxFramesInFlight = 2;
  // D630: a read back the game waits for (D430's undergrowth masks) was queued in this frame. For `frames` frames after
  // one, Present keeps the GPU at most `depth` frames behind instead of kMaxFramesInFlight: the read back then has less
  // GPU work ahead of it, and the game's wait for it (its fence) is shorter. depth 0: off. The renderer's thread.
  void NoteReadBack() { last_read_back_frame_.store(frame_ + 1, std::memory_order_relaxed); }
  void SetReadBackDepth(uint64_t depth, uint64_t frames) { read_back_depth_ = depth, read_back_frames_ = frames; }
  // The frames presented at the read backs' depth since the last call (the log's).
  uint64_t TakeReadBackDepthFrames() { return read_back_depth_frames_.exchange(0, std::memory_order_relaxed); }
  // V-Sync whatever native_x_renderer_present_mode says (frame generation, D123: FIFO shows the generated frame and
  // the game's a refresh apart; without it the game's would take the generated one's place).
  void ForceVsync(bool on) {
    force_vsync_ = on;
    present_mode_applied_ = false;
  }

  // For the log: the frames presented and completed (frame fence), and DiligentCore's command queue fence
  // (next and completed values), which its dynamic heap and queries wait on.
  struct FenceState {
    uint64_t frames_presented, frames_completed, queue_next, queue_completed;
  };
  FenceState GetFenceState();
  // The video memory as the driver reports it (native_x_renderer.h QueryVideoMemory). Any thread.
  bool QueryVideoMemory(VideoMemory* out);
  // Frames presented so far, and the last one the GPU finished.
  uint64_t frames_presented() const { return frame_; }
  uint64_t frames_completed() const { return frame_fence_->GetCompletedValue(); }
  // NXR_STAGE_DUMP (a diagnosis aid, device.cpp): the texture at this moment of the frame, written with the frame's dump.
  void DumpStage(const char* tag, Diligent::ITexture* texture);

 private:
  // Waits until the GPU has finished the frame kMaxFramesInFlight frames back (Present's wait).
  double WaitForFramesInFlight();
  // NXR_FRAME_DUMP (a diagnosis aid): the frame about to be presented, written to a file.
  void DumpFrame();
#if defined(__APPLE__)
  void TakeShot();  // F12 (g_shot_sink)
#endif
  Diligent::RefCntAutoPtr<Diligent::ITexture> dump_staging_;
  struct StageCopy {
    std::string tag;
    Diligent::RefCntAutoPtr<Diligent::ITexture> staging;
    uint64_t frame = ~0ull;
  };
  std::vector<StageCopy> stages_;

  void* window_ = nullptr;
  Diligent::RefCntAutoPtr<Diligent::IRenderDevice> device_;
  Diligent::RefCntAutoPtr<Diligent::IDeviceContext> context_;
  Diligent::RefCntAutoPtr<Diligent::ISwapChain> swap_chain_;
  Diligent::RefCntAutoPtr<Diligent::IFence> frame_fence_;
  uint64_t frame_ = 0;
  std::atomic<uint64_t> last_read_back_frame_{0};  // D630
  uint64_t read_back_depth_ = 0, read_back_frames_ = 0;
  std::atomic<uint64_t> read_back_depth_frames_{0};
  std::chrono::steady_clock::time_point present_start_{};  // opt-linux: NXR_PRESENT_PARTS (Present)
  // native_x_renderer_present_mode as the swap chain was last given it.
  void ApplyPresentMode();
  // native_x_renderer_present_mode, or "vsync" while ForceVsync is on.
  std::string WantedPresentMode() const;
  bool VsyncMailbox() const;
  std::string present_mode_;
  bool present_mode_applied_ = false;
  bool force_vsync_ = false;
  // Issue 26 (14 Nov 2026): the swap chain on the window, made at Create and again by RebuildSwapChain.
  bool CreateSwapChain();
  void LogIdentity();  // rendering plan stage 1b: the card, driver and answers in one line
  // A swap chain call threw (DiligentCore throws when Vulkan cannot make the swap chain again, for a present mode
  // change or the window's new size): the GPU waited for, the swap chain released and a new one made from nothing, as
  // at the start, and V-Sync from then on (a present mode change is such a remake). False when none could be made.
  bool RebuildSwapChain(const char* where, const char* what);
  bool RemakeSwapChain();
  bool vsync_fallback_ = false;
  uint32_t rebuilds_ = 0;
  // NXR_DEVICE_FAULT=1 (a diagnosis aid, D229): VK_EXT_device_fault on, and a lost device's fault report in the log.
  bool fault_report_ = false, fault_reported_ = false;
  void ReportFault();
  void StartBindingReport();
  void StartMarkers();

 public:
  // D229: NXR_RACE_CHECK=1: every Vulkan command DiligentCore records is checked: a thread other than the recorder's
  // recording into the recorder's command buffer while the recorder has work in hand is a race, logged once per call
  // stack (module and offset, for llvm-symbolizer). NXR_RACE_SELFTEST=1: one such race made on purpose at the start (its
  // command not passed on), to show the check works.
  void RaceSelfTest();
  // D229: with NXR_DEVICE_FAULT=1, breadcrumbs (VK_AMD_buffer_marker): a pass's start (top of the pipe) and end (bottom)
  // written by the GPU into memory read after a lost device, so the report names the passes the GPU was in. `slot`
  // 0 to 63; `name` kept (a string literal).
  void FaultMarker(Diligent::IDeviceContext* context, int slot, bool begin, const char* name);

 private:
  // D159: a size the surface did not take (UpdateSize), not asked for again until the SDK's size changes.
  uint32_t refused_width_ = 0, refused_height_ = 0;
  int real_size_notes_ = 0;
  Recorder recorder_;
};

}  // namespace native_x_renderer
