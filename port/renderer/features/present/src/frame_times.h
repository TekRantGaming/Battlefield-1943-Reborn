// What a frame took on the thread that draws and on the graphics card, for who shows or logs it: Reborn's box, the
// line of the renderer's numbers (track hud), Reborn's black box. The program fills it at each frame's end
// (port/app/src/bind_render_times.cpp).
//
// The card's time is what it worked on the frame. A frame goes to it in several submits. In front of a submit it has nothing
// to do while the game, its frame limit or our thread holds the next draws back, and the last submit waits for the window's
// next picture, with V-Sync for most of a refresh. So each submit is timed by itself and a frame's time is their sum.
// NativeXRenderer's FrameTimer (renderer.cpp; MIT, Copyright (c) 2026 Gustavo Garcia) has one time stamp before the frame's
// first command and one behind its last. It waits for the window's picture in front of the first, so that wait is not in
// its number; the pauses between its submits are.
#pragma once
#include <cstdint>
#include <vector>

#include "../../../backend/backend.h"

namespace bf::render::present {

struct FrameTimes {
  uint64_t frame = 0;  // the number of the game's swap that ended it, which Reborn's lines of a long frame count too
  // Milliseconds. `interval` is from the frame before being ended to this one; the waits and the parts below lie in it,
  // and what is left of it are the draws.
  double interval = 0.0;
  double game_wait = 0.0;   // waiting for the game's calls
  double card_wait = 0.0;   // waiting for the graphics card: the frame two back, or texels that the game reads
  // On the thread that shows the pictures these two are the last picture's, beside the interval and not in it.
  double picture = 0.0;     // the swap chain's next picture
  double present = 0.0;     // the driver's present
  double submit = 0.0;      // the driver's submits
  double clears = 0.0, resolves = 0.0;
  double effects = 0.0;     // the features' own passes
  double show = 0.0;        // the picture put together: the gamma ramp, the scaling, the menus drawn over it
  double overlay = 0.0;     // waiting for the window's thread, which builds Reborn's menus
  double memory = 0.0;      // the driver making memory, buffers and images
  double pipelines_ms = 0.0;  // pipelines and shaders made on this thread
  double pipeline_waits_ms = 0.0;  // draws waiting for a pipeline another thread makes
  double renderer = 0.0;    // the thread's own work: the interval without all that it waited for
  double ran = 0.0;         // the processor time of the thread
  double room = 0.0;        // the game's thread waiting for this one: for room in the stream, or for its calls played
  uint32_t behind = 0;      // frames that the game has ended and that are not shown yet
  uint32_t draws = 0, drawn = 0;
  uint32_t pipelines = 0;   // made on this thread
  uint32_t textures = 0, texture_kb = 0;  // read from the game's memory
  double textures_ms = 0.0;               // for that, a part of the draws
  // The newest frame that the card has finished, and how long it worked on it. 0: none is known.
  uint64_t card_frame = 0;
  double card = 0.0;
};
// The last frame that was shown. False before the first. On the thread that draws; a feature's present() is on it.
bool last_frame(FrameTimes& out);
void set_last_frame(const FrameTimes& times);

// How long the card worked on each frame. On the thread that records.
class CardTimer {
 public:
  CardTimer() = default;
  CardTimer(const CardTimer&) = delete;
  CardTimer& operator=(const CardTimer&) = delete;
  ~CardTimer() { destroy(); }

  // False when the card has no timestamps; the calls below then do nothing.
  bool create(backend::Device& device);
  void destroy();
  // A command buffer was begun and nothing stands in it yet; it is about to be ended. Outside a render pass. Two may be
  // open at once, which one submit takes.
  void begin(VkCommandBuffer cmd);
  void end(VkCommandBuffer cmd);
  // The submit of all that was ended since the last one.
  void submitted(uint64_t point);
  // What was submitted since the last call was this frame.
  void frame(uint64_t number);
  // The oldest frame that the card has finished and nobody took. Never waits. A frame of which a part was not timed (more
  // submits than there is room for, or one that the driver refused) is left out.
  bool take(uint64_t& frame, double& ms);

 private:
  struct Frame {
    uint64_t number = 0, point = 0;
    uint64_t first = 0, last = 0;  // its command buffers, the last one not in it
    bool whole = false;
  };
  struct Open {
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    uint32_t query = 0;
  };
  static constexpr uint32_t kPieces = 1024, kFrames = 32;  // command buffers and frames that the card may be behind

  backend::Device* device_ = nullptr;
  VkQueryPool pool_ = VK_NULL_HANDLE;  // two for each command buffer
  // Counted from the start; each stands at its number modulo the room.
  uint64_t pieces_ = 0, sent_ = 0, read_ = 0;  // begun, submitted, and those whose places are free again
  uint64_t frames_ = 0, taken_ = 0;
  uint64_t first_ = 0, point_ = 0;  // of the frame being recorded
  bool whole_ = true, ended_ = false;
  Frame kept_[kFrames];
  Open open_[2];
  std::vector<uint64_t> ticks_;
};

}  // namespace bf::render::present
