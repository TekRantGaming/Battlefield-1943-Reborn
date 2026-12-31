// What the parts of a frame (gpu_parts.h) take on the graphics card, for who asks the API: Reborn's benchmark report,
// its black box of slow frames, and a line in the log (api.h, GpuSectionTotals and GpuSectionsOfFrame). On with the
// setting native_x_renderer_gpu_sections, which the rows of Reborn's Diagnostics switch, in one frame of
// native_x_renderer_gpu_sections_every.
//
// A timestamp before a part and one behind it, in a ring of frames; a frame's are read once the card has passed its
// submit. Nothing ever waits: while the ring is full a frame is not timed. A part that goes over the end of a submit is timed
// in two pieces, so that the card's wait for the next submit is in none (as in the whole frame's, features/present/src/
// frame_times.h).
//
// Everything is on the thread that uses the session.
#pragma once
#include <cstdint>

#include "../../draw/src/session.h"
#include "gpu_parts.h"

namespace bf::render::features {

class GpuSections final : public PartTimer, public draw::HostSession::SubmitListener {
 public:
  GpuSections() = default;
  GpuSections(const GpuSections&) = delete;
  GpuSections& operator=(const GpuSections&) = delete;
  ~GpuSections() override { detach(); }

  void attach(draw::HostSession& session);
  void detach();  // the queries stay with the device: commands that use them may still wait to be submitted

  // The end of a frame, before its last submit: records into its commands. `number` is the one that the API is asked
  // for (FrameDiagnostics::frame).
  void end_frame(uint64_t number);
  // Whether the frame being recorded is timed.
  bool on() const { return now_ != nullptr; }
  // The time of a whole frame, which the program takes itself. Any thread.
  static void whole_frame(uint64_t number, double ms);

  // PartTimer.
  void begin(VkCommandBuffer cmd, GpuPart part) override;
  void end(VkCommandBuffer cmd, GpuPart part) override;
  // SubmitListener.
  void begun(VkCommandBuffer cmd, bool in_front) override;
  void ending(VkCommandBuffer cmd, bool in_front) override;
  void submitted(uint64_t point) override;

  uint64_t frames_left_out() const { return left_out_; }  // no place in the ring was free

 private:
  static constexpr uint32_t kFrames = 6;  // the card is at most two frames behind
  static constexpr uint32_t kUses = 128;  // of parts, in a frame
  enum class State : uint8_t { kFree, kOpen, kEnded, kSubmitted };
  struct Frame {
    State state = State::kFree;
    uint64_t number = 0, point = 0;
    uint32_t uses = 0;
    GpuPart part[kUses] = {};
  };
  bool make_pool();
  void read(uint32_t place);

  draw::HostSession* session_ = nullptr;
  VkQueryPool pool_ = VK_NULL_HANDLE;  // kFrames times kUses pairs
  bool failed_ = false;
  Frame frames_[kFrames];
  Frame* now_ = nullptr;                        // the frame being recorded, null: it is not timed
  uint8_t open_[size_t(GpuPart::kCount)] = {};  // the use that a part is in, plus one
  bool cut_[size_t(GpuPart::kCount)] = {};      // it goes on in the next submit
  uint64_t left_out_ = 0;
};

}  // namespace bf::render::features
