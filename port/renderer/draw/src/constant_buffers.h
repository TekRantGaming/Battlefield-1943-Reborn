// The constant buffers of the host draws on our backend (task T-0041, item 4 of docs/renderer-draw.md "What is
// left"): set 1 of the translated shaders, five uniform buffers a draw (constants.h says what each holds).
//
// One upload buffer is a ring. A draw writes what its buffers hold (its pieces) straight into it, and binds them with
// one descriptor set of dynamic uniform buffers and their offsets (Pipelines makes set 1's layout with dynamic
// uniform buffers for that), so a draw writes no descriptor. The set has a sixth buffer, last frame's vertex floats,
// for the shaders made for the object motion (shader_info.h). A piece whose bytes would be the ones last written for
// its binding is not written again: it is bound where it is. The caller knows which those are (HostDraws, from what
// changed since the draw before), so nothing is compared and no copy is kept. NativeXRenderer binds only the bool and
// loop constants again (its D81), and writes the others at every draw.
//
// `close(point)`: the pieces written since the last close are read by the submit with that point on the queue given
// to create. They are free once the queue has passed it. A full ring waits for its oldest closed piece; when nothing
// is closed, `place` fails and the caller submits and closes first. The ring must hold what the frames in flight
// write, else the game's thread waits for the GPU in every frame: a frame of Battlefield 1943 has about 3,000 draws
// of 2 to 3 KiB (session.h SessionConfig::constant_bytes).
//
// A draw drawn again later in the frame (HostDraws::replay) binds its pieces again: `keep` says whether they are
// still there and holds them for the next submit.
//
// Threads: one thread at a time.
#pragma once
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include "../../backend/backend.h"
#include "constants.h"
#include "shader_info.h"

namespace bf::render::draw {

class ConstantBuffers {
 public:
  ConstantBuffers() = default;
  ConstantBuffers(const ConstantBuffers&) = delete;
  ConstantBuffers& operator=(const ConstantBuffers&) = delete;
  ~ConstantBuffers() { destroy(); }

  // The bytes each binding is bound with: the system constants, 256 vectors of floats for each stage, the bool and
  // loop words, the fetch words, last frame's vertex floats.
  static constexpr uint32_t kRange[kConstantsBindings] = {sizeof(SystemConstants), 4096, 4096, 4 * kBoolLoopWords,
                                                          4 * kFetchWords,         4096};

  // `layout`: Pipelines::constants_layout(). `capacity`: the ring's bytes.
  bool create(backend::Device& device, backend::Allocator& allocator, backend::Queue& queue,
              VkDescriptorSetLayout layout, VkDeviceSize capacity, std::string* error);
  // The GPU must be done with the ring.
  void destroy();

  // What a draw binds: the set and the offsets of its buffers, in binding order.
  struct Bound {
    VkDescriptorSet set = VK_NULL_HANDLE;
    uint32_t offsets[kConstantsBindings] = {};
    uint64_t oldest = 0;  // where its oldest piece was written, counted from the start (for keep)
  };
  // Whether the piece last written for a binding is still open, so that `bind` may give it again: none was closed
  // since.
  bool held(uint32_t binding) const { return last_[binding].held; }
  // The places of a draw's new pieces: `bytes[i]` of binding i, 0 for a piece that is not written. Its bytes go to
  // `to[i]` before the submit, in order; the memory is not cached, so nothing is read there. False, with nothing
  // taken, when the ring holds no room and nothing closed can be waited for: submit, close, and ask again. False also
  // for a piece larger than its binding.
  bool place(const uint32_t (&bytes)[kConstantsBindings], uint8_t* (&to)[kConstantsBindings]);
  // What a draw binds: the pieces last written for the bindings its shaders read (bit i of `read` for binding i),
  // which must be held. The others stay where they were bound: nothing reads them.
  void bind(uint32_t read, Bound& out);
  // The bytes of the piece last written for a binding. Slow to read: for checks.
  const uint8_t* written(uint32_t binding) const { return buffer_.data() + last_[binding].place; }
  // Whether the pieces of an earlier draw are still in the ring. If so they stay there until the submit of the next
  // close has passed.
  bool keep(const Bound& bound);
  // An earlier draw's constants with some of them changed: `bytes` and `data` of the pieces to write, 0 for the others,
  // whose places are those of `from`, which must be kept (keep). False as `place`. What `held` says stays.
  bool change(const Bound& from, const uint32_t (&bytes)[kConstantsBindings],
              const void* const (&data)[kConstantsBindings], Bound& out);
  // The pieces written since the last close are read by the submit with this point.
  void close(uint64_t point);

  struct Stats {
    uint64_t draws = 0;                        // calls of `bind`
    uint64_t written[kConstantsBindings] = {};  // pieces, by their binding; every other one was bound again
    uint64_t written_bytes = 0;                // into the ring, without the alignment
    uint64_t waits = 0;                        // how often a draw waited for the GPU to pass its oldest pieces
  };
  const Stats& stats() const { return stats_; }
  VkBuffer buffer() const { return buffer_.handle; }
  VkDeviceSize capacity() const { return capacity_; }

 private:
  bool wait_oldest();
  // Room for some of a draw's pieces in one run, all or none. `head_` and `place_` are where the run begins.
  bool reserve(const uint32_t (&bytes)[kConstantsBindings]);
  uint32_t aligned(uint32_t bytes) const { return (bytes + alignment_ - 1) & ~(alignment_ - 1); }
  static constexpr uint64_t kPending = UINT64_MAX;  // a segment kept for the next close: its point is not known yet

  backend::Device* device_ = nullptr;
  backend::Allocator* allocator_ = nullptr;
  backend::Queue* queue_ = nullptr;
  backend::Buffer buffer_;
  VkDescriptorPool pool_ = VK_NULL_HANDLE;
  VkDescriptorSet set_ = VK_NULL_HANDLE;
  VkDeviceSize capacity_ = 0;
  uint32_t alignment_ = 256;  // a power of two, which the capacity is a multiple of
  // Bytes counted from the start, never wrapping: the ring's place is the count modulo the capacity.
  uint64_t head_ = 0, tail_ = 0, open_begin_ = 0;
  uint32_t place_ = 0;  // that of head_
  struct Segment {
    uint64_t end, point;
  };
  std::deque<Segment> closed_;
  uint64_t kept_from_ = UINT64_MAX;  // the oldest piece kept since the last close
  // The piece last written for each binding.
  struct Last {
    bool held = false;    // since the last close
    uint32_t place = 0;   // in the ring
    uint64_t at = 0;      // counted from the start
  };
  Last last_[kConstantsBindings];
  Stats stats_;
};

}  // namespace bf::render::draw
