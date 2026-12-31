// A recording of some frames of the game's calls, to measure and to compare the draw path without the game (track core
// of docs/recomp-into-decomp.md). ../tools/bench.py plays it.
//
// BF_DRAW_TAPE=<file>,<first frame>,<frames> in the environment: at the end of the frame before <first frame> the
// session writes what guest memory holds, then every call it gets, in order, with the native state of each draw and the
// bytes of each announced range. A tape holds the game's memory, so it stays on the PC that made it (rule 3).
//
// <first frame> as 40s: 40 seconds after the session began.
//
// BF_DRAW_TAPE_MORE=<seconds>,<tapes>: another one begins that long after the last, until there are so many, in files
// numbered from 2 on (<name>-2.tape). A match that goes round the maps leaves one of each that way.
//
// BF_DRAW_TAPE_SMALL=1: of each draw only what its state has other than the one before, a tenth of the bytes (3 instead of
// 50 MB for a frame with 2,500 draws). So a tape can be as long as a turn or a flight. card_bench reads these too.
//
// The session's thread only copies. A thread of the tape's own writes the file: a busy disk once took 30 seconds for
// one, and the match's server had given the player up by then.
#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../../device/src/state.h"
#include "../../resources/src/ranges.h"
#include "clear.h"
#include "host_draw.h"
#include "host_resolve.h"
#include "resolve.h"
#include "targets.h"

namespace bf::render::draw {

enum class TapeEvent : uint32_t {
  kMemory = 1,  // address, then its bytes: what guest memory holds when the tape starts
  kDraw,
  kClear,
  kResolve,
  kAnnounce,     // address, size, source, then the range's bytes as they are then
  kNote,         // address, size, cpu write
  kFrontBuffer,  // address
  kFlush,
  kFrame,  // the end of a frame
  kEnd,
  kDrawChanged,  // kDraw with what differs of its state from the draw before: each a number of 32 bytes, then those
};

// The head of a tape. A tape is read by the build that wrote it or one with the same structures: the sizes say so.
struct TapeHeader {
  uint32_t magic = 0x31544642;  // "BFT1"
  uint32_t draw_bytes = 0, state_bytes = 0, sent_bytes = 0, plan_bytes = 0;
  float scale = 1.0f, shadow_scale = 0.0f;
  int32_t msaa = 1;
  uint32_t frames = 0;
  uint32_t memory_bytes = 0;
  char set_path[1020] = {};
  float scale_y = 0.0f;  // 0: `scale`, as in the tapes that were made before it was there
  char alpha_to_coverage[32] = {};
};

// A draw without its state.
struct TapeDraw {
  DrawPart part;
  uint32_t program_control = 0, context_misc = 0, interpolator_control = 0;
  uint64_t vertex_hash = 0, pixel_hash = 0;
  bool pixel_loaded = false;
  GuestSurface surfaces[5];
};

struct TapeResolve {
  ResolvePlan plan;
  HostResolveCall call;
  GuestSurface surfaces[5];
};

struct TapeClear {
  float color[4] = {};
  float z = 0.0f;
  uint32_t stencil = 0, ops = 0, tiled = 0;
  GuestSurface surfaces[5];
};

// The part of the native state in front of its list of hand overs, which a draw does not read: plain words.
size_t tape_state_bytes();
void tape_header(TapeHeader& out);
// Whether a tape's structures are this build's.
bool tape_fits(const TapeHeader& header);

// A file that a thread of its own writes, in the order of the calls.
class TapeFile {
 public:
  explicit TapeFile(std::FILE* file) : file_(file), thread_([this] { run(); }) {}
  ~TapeFile();  // waits until all of it is on the disk
  void add(const void* bytes, size_t size);
  void close();  // nothing more is added
  // After close: all of it is with Windows, and the file is closed.
  bool written() const { return written_.load(std::memory_order_acquire); }

 private:
  void run();
  void hand_over();

  static constexpr size_t kBlock = size_t(8) << 20;
  std::FILE* file_;
  std::vector<char> block_;  // what add fills
  std::mutex mutex_;
  std::condition_variable more_;
  std::deque<std::vector<char>> blocks_;  // under mutex_
  bool closed_ = false;                   // under mutex_
  std::atomic<bool> written_{false};
  std::thread thread_;  // last: it uses the others
};

class Tape {
 public:
  // From BF_DRAW_TAPE, else null.
  static std::unique_ptr<Tape> from_environment();

  // Told by the session. `frame` counts its frames.
  void end_frame(uint64_t frame, TapeHeader header, const resources::PhysicalMemory& memory);
  void draw(const DrawCall& call);
  void clear(const ClearPlan& plan, const GuestSurface (&surfaces)[5], bool tiled);
  void resolve(const ResolvePlan& plan, const HostResolveCall& call, const GuestSurface (&surfaces)[5]);
  void announce(uint32_t address, uint32_t size, resources::Source source, const resources::PhysicalMemory& memory);
  void note(uint32_t address, uint32_t size, bool cpu_write);
  void front_buffer(uint32_t address);
  void flush();

 private:
  void write(TapeEvent event, const void* a, size_t a_bytes, const void* b = nullptr, size_t b_bytes = 0,
             const void* c = nullptr, size_t c_bytes = 0);
  void start(TapeHeader header, const resources::PhysicalMemory& memory);

  std::string path_;
  uint64_t first_ = 0, frames_ = 0, left_ = 0;  // the frames of this tape that are to come
  uint32_t tapes_ = 1, number_ = 1;
  double pause_ = 0.0;  // seconds to the next
  double begins_ = 0.0;  // the first one's, in seconds, in place of `first_`
  std::chrono::steady_clock::time_point ended_{};
  std::unique_ptr<TapeFile> file_;                  // the tape that is recorded now
  std::vector<std::unique_ptr<TapeFile>> earlier_;  // those that are still on their way to the disk
  bool done_ = false;
  size_t piece_ = 1;               // the bytes of each of `readable_`
  std::vector<bool> readable_;     // of guest memory, at the start of this tape
  bool small_ = false;            // BF_DRAW_TAPE_SMALL
  std::vector<uint8_t> state_;    // the last draw's, of this frame; empty: none
  std::vector<uint8_t> changed_;
};

}  // namespace bf::render::draw
