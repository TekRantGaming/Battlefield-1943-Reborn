// The draws of the main view matched with the last frame's, to tell what moved on its own: the matching of
// NativeXRenderer 0.4.8.12 (motion.cpp, its D48, D122, D143 and D806 to D818, D1004), written again. NOTICE has the
// licence.
//
// A draw is known by a key: its vertex shader, its vertex and index data, its count. Several draws with one key are
// told apart by their constants: the closest of the last frame's is the same object. It moved when its vertex
// constants changed, apart from the registers that the whole view shares (the camera's), which each frame finds for the
// next. A key drawn more than 16 times in the last frame (plants, grass) is not matched: it keeps the camera's motion.
//
// The answers are NativeXRenderer's. What is done another way: the last frame's draws are found in a table by their
// key, not in a sorted list made at each frame's end, and what a draw keeps for the next frame is its constants and a
// line in that table.
//
// Host C++20, nothing of the game and no Vulkan. One thread at a time, but `crowded` may be asked from another thread
// between two end_frame calls. test/ compares it with NativeXRenderer's code.
#pragma once
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace bf::render::features::motion {

// A fast hash of 16 byte blocks, for keys and constants. Not a stored format: it may change.
uint64_t hash_blocks(const void* data, size_t bytes);

class ObjectMotion {
 public:
  // A draw of the main view that writes depth. `constants`: the float constants its vertex shader reads, 16 bytes each,
  // with their register numbers, which ascend. The answer: the same object's constants in the last frame when it moved
  // since, null when it did not or is new. `matched`: the same object's constants whether it moved or not, null when it
  // is new. Both are valid until end_frame.
  const uint8_t* match(uint64_t key, const uint8_t* constants, const uint8_t* registers, uint32_t count,
                       const uint8_t** matched = nullptr);
  // Whether `match` would leave a draw of this key to the camera's motion without a look at its constants, and that
  // answer without them (D1004).
  bool crowded(uint64_t key) const;
  void match_crowded(uint64_t key);

  // For the draw `match` was last called with, `previous` its answer. The first position in its list of constants,
  // outside [from, to), whose value changed by more than noise; -1: none.
  int first_changed_outside(const uint8_t* constants, const uint8_t* previous, uint32_t from, uint32_t to) const;
  // One or two of its constants changed, and not as an object's matrix does that moved without turning: a value that
  // follows the camera, such as a distance or a fade (D813, D816). True also when none changed.
  bool changed_like_a_camera_value(const uint8_t* constants, const uint8_t* previous) const;

  // The time spent on matching since end_frame. Past 2 ms a frame, a draw is compared only with the four draws of its
  // key that are closest by their bounds (D143). NativeXRenderer times each match; here the caller tells it.
  void spend(uint64_t nanoseconds) { spent_ += nanoseconds; }

  // The frame's draws become the last frame's.
  void end_frame();

  struct Stats {
    uint64_t matched = 0, moved = 0, crowded = 0;
    uint64_t still = 0;       // found unchanged
    uint64_t candidates = 0;  // the last frame's draws of the keys matched
    uint64_t ruled_out = 0;   // of them, not compared: their bounds were too far
    uint64_t limited = 0;     // draws matched past the frame's time
  };
  const Stats& stats() const { return stats_; }

  static constexpr uint32_t kCrowd = 16;            // a key drawn more often is not matched
  static constexpr uint64_t kBudget = 2'000'000;    // nanoseconds a frame
  static constexpr uint32_t kLimited = 4;

 private:
  // A summary of the constants the view does not share: the sums of four groups of them and eight of them whole. Two
  // draws are at least as far apart as their summaries are.
  static constexpr uint32_t kGroups = 4, kSamples = 8;
  struct Bounds {
    double sums[kGroups * 4];
    float samples[kSamples * 4];
    uint32_t kept;  // how many constants it holds
  };
  static constexpr uint32_t kNone = ~0u;
  struct Entry {
    uint64_t hash = 0;  // of the constants the view does not share, when `hashed`
    uint32_t constants = 0, registers = 0;  // where they are in the frame's bytes
    uint32_t count = 0;                     // 0: a crowded key's draw, kept without them
    uint32_t bounds = kNone;
    uint32_t next = kNone;  // the key's next draw in this frame
    bool hashed = false;
  };
  struct Slot {
    uint64_t key = 0;
    uint32_t first = 0, last = 0, draws = 0;  // draws 0: free
  };
  struct Frame {
    std::vector<Entry> entries;
    std::vector<uint8_t> constants, registers;
    std::vector<Bounds> bounds;
    std::vector<Slot> slots;  // a power of two, at most half full
    uint32_t keys = 0;
    const Slot* find(uint64_t key) const;
    void add(uint64_t key, const Entry& entry);
    void clear();
  };
  struct Run {
    uint16_t from, to;
  };

  bool same(const uint8_t* constants, const uint8_t* old) const;
  void distance(const uint8_t* constants, const uint8_t* old, float& closest, const uint8_t*& best) const;
  void summarize(Entry& entry, Frame& frame);
  bool uses(uint32_t position) const;
  bool rotation_at(const uint8_t* constants, uint32_t position) const;

  Frame frames_[2];
  uint32_t current_ = 0;
  // The last matched draw's constants that the view does not share, as runs of positions in its list.
  Run runs_[129];
  uint32_t run_count_ = 0;
  std::vector<uint8_t> scratch_;
  uint64_t spent_ = 0;
  // The registers the view shares, and what this frame's draws say of the next.
  std::bitset<256> shared_, mixed_;
  uint64_t values_[256][2] = {};
  uint32_t users_[256] = {};
  uint32_t draws_ = 0;
  Stats stats_;
};

}  // namespace bf::render::features::motion
