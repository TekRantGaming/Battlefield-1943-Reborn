// Resolves whose texels the game's own code reads (NativeXRenderer's D430, H17 of docs/r2d/core.md). Battlefield 1943
// draws a 64 x 64 mask for each cell of its undergrowth, resolves it, waits for the GPU, and its jobs place grass,
// ferns and bushes from the mask. Our Resolves stay on the host, so without this the jobs read zeros (D165,
// features/frame/frame_points.h) and the level has no undergrowth.
//
// After such a Resolve its texels are copied, in the frame's commands, into a buffer the CPU reads. Nothing waits for
// the copy. The program calls finish when it knows that the GPU passed a submit, before it lets a fence of the game's
// pass, and finish writes the texels of every copy up to there to guest memory, in the guest's layout. So the game
// reads what the console's Resolve wrote, at the time it read it there.
//
// Threads: finish from any. The rest on the session's thread.
#pragma once
#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <vector>

#include "../../draw/src/session.h"

namespace bf::render::features {

class CpuReads {
 public:
  CpuReads() = default;
  CpuReads(const CpuReads&) = delete;
  CpuReads& operator=(const CpuReads&) = delete;
  ~CpuReads() { stop(); }

  // `physical` is guest physical memory from GPU address 0, `size` bytes. The session must live until stop.
  void start(draw::HostSession& session, uint8_t* physical, uint64_t size);
  // What is not written yet never is. The buffers stay until the session's allocator goes, as what the features made
  // does: the GPU may still use them.
  void stop();

  // After the session recorded a Resolve of slice 0 into the flat texture at a GPU address. False: no such texture, a
  // format we do not pack (only k_8_8_8_8), or too much is on its way: guest memory keeps what it holds.
  bool record(uint32_t address);
  // The GPU has passed `point`, the point of a submit of the session's (backend.h, Queue). Cheap when nothing waits.
  void finish(uint64_t point);

  struct Counts {
    uint64_t recorded = 0, refused = 0;  // record's answers
    uint64_t written = 0;                // copies written to guest memory
    uint64_t changed = 0;                // of those: guest memory held something else
    uint64_t held = 0;                   // of those: not all zeros
    uint64_t buffers = 0, buffer_bytes = 0;
  };
  Counts counts() const;

 private:
  // The buffers of the copies on their way: 64 MB is more than 600 masks at a render scale of 2.5.
  static constexpr uint64_t kMostBytes = uint64_t(64) << 20;
  static constexpr uint64_t kNothing = ~uint64_t(0);

  struct Copy {
    uint64_t after = 0;  // the session's last submit when it was recorded: a later point holds it
    uint32_t buffer = 0;
    uint32_t width = 0, height = 0;  // host texels
    draw::ResolvedTexture::GuestLayout to;
  };
  struct Back {
    backend::Buffer memory;
    bool taken = false;
  };

  void write(const Copy& copy);

  draw::HostSession* session_ = nullptr;
  uint8_t* physical_ = nullptr;
  uint64_t size_ = 0;
  mutable std::mutex mutex_;  // of everything below
  std::deque<Copy> copies_;   // in the order of their submits
  std::vector<Back> buffers_;
  Counts counts_;
  std::atomic<uint64_t> oldest_{kNothing};  // the first copy's `after`
};

}  // namespace bf::render::features
