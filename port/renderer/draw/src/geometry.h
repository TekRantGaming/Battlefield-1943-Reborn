// The geometry buffers of the host draws (task T-0041, point 1 of docs/renderer-draw.md "What is left"): guest
// memory on the GPU, the built in index buffer and the frame's converted indices, on our Vulkan backend. Nothing
// from the game, from ReXGlue, from NativeXRenderer or from DiligentCore is in this file.
//
// - Guest memory: one device buffer as large as guest physical memory (512 MiB), byte for byte at the guest
//   physical address. The translated vertex shaders fetch vertices from it as a storage buffer, and a draw with the
//   guest's own indices binds it as its index buffer at the guest address, as NativeXRenderer does with its mirror.
//   It is filled by range: only the parts of a range a draw reads that T-0042's BufferUploads names (never
//   uploaded, or announced since their upload). Nothing watches pages.
//   The card reads about a third of the 512 MB as vertices and indices. So the buffer is sparse where the device
//   promises zeros for what has no memory: 2 MB of the card's memory come at the first write into them. On a full card
//   the whole buffer cost 350 MB for nothing (docs/r2d/core.md).
// - The built in index buffer of Primitives, uploaded once.
// - The converted indices of the frame (Primitives::converted), copied into one device buffer at the same offsets.
//
// Copies go through the backend's staging ring, on the queue that draws. A copy is recorded outside a render pass;
// `before_draws` records the barrier that makes the copies visible to the draws that follow.
//
// Threads: one thread at a time, like the backend's Staging ring.
#pragma once
#include <algorithm>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "../../backend/backend.h"
#include "../../resources/src/ranges.h"
#include "primitives.h"

namespace bf::render::draw {

struct GeometryConfig {
  VkDeviceSize guest_bytes = Primitives::kPhysicalBytes;  // guest physical memory, 512 MiB
  VkDeviceSize converted_bytes = VkDeviceSize(32) << 20;  // NativeXRenderer's kConvertedBufferSize
  VkDeviceSize staging_bytes = VkDeviceSize(32) << 20;    // the upload ring
  bool sparse = true;  // memory for the written parts alone, when the device can
};

// What a host draw binds as its index buffer.
struct IndexBinding {
  bool indexed = false;  // false: the draw takes its vertices in order (vkCmdDraw)
  VkBuffer buffer = VK_NULL_HANDLE;
  VkDeviceSize offset = 0;
  VkIndexType type = VK_INDEX_TYPE_UINT16;
  uint32_t count = 0;    // indices, or vertices when not indexed
  bool restart = false;  // primitiveRestartEnable of the pipeline
};

// Why a host draw cannot bind its indices.
enum class IndexProblem : uint32_t {
  kNone = 0,
  kNoBuiltin,           // the draw names the built in buffer, but the capabilities made none
  kConvertedOverflow,   // the frame's converted indices do not fit in the converted buffer
  kConvertedNotCopied,  // the converted indices of the draw were not copied with upload_converted
  kGuestRange,          // the guest index range is past the end of the guest buffer
  kUnknownSource,
};
const char* index_problem_name(IndexProblem problem);

class Geometry {
 public:
  Geometry() = default;
  Geometry(const Geometry&) = delete;
  Geometry& operator=(const Geometry&) = delete;
  ~Geometry() { destroy(); }

  // Makes the buffers, fills guest memory with zeros and copies the built in indices of `primitives`, and waits
  // for that on `queue`, the queue the draws are submitted on. N07 (task T-0245, NativeXRenderer 0.4.8.7): when the
  // device's maxStorageBufferRange is below 512 MB the guest buffer is bound as 2 or 4 storage buffers of equal
  // parts, as the translator's GetSharedMemoryStorageBufferCountLog2 reads it (memory_parts). Fails only when a
  // quarter of guest memory is still above that range.
  bool create(backend::Device& device, backend::Allocator& allocator, backend::Queue& queue,
              const Primitives& primitives, const GeometryConfig& config, std::string* error);
  // Waits for the queue to pass every submit that used the buffers, then frees them.
  void destroy();

  // The guest range a host draw reads indices from: its own index buffer (kGuest), or the guest's indices the
  // vertex shader reads itself (kBuiltinForGuest). Empty otherwise.
  static resources::Range index_range(const HostDraw& draw);

  // Records the copies of the parts of guest physical [begin, end) that `uploads` says are out of date, from
  // `physical` (guest physical address 0 on the host). The range is clipped to the guest buffer. Returns the bytes
  // copied. False in `ok` when an upload buffer could not be made (out of memory); the parts are then lost.
  uint64_t upload_guest(VkCommandBuffer cmd, resources::BufferUploads& uploads, uint32_t begin, uint32_t end,
                        const uint8_t* physical, bool* ok = nullptr);
  // upload_guest in two steps, for a caller that must know whether anything is copied before it records (a draw ends
  // its render pass first): the parts of [begin, end) to copy, clipped to the guest buffer, counted as uploaded from
  // now on; then their copies. The parts must be copied before the next announcement.
  std::vector<resources::Range> take_guest(resources::BufferUploads& uploads, uint32_t begin, uint32_t end) const;
  // The same, put after what `parts` holds. With `late`, the parts that may not go in front (below) come there.
  void take_guest(resources::BufferUploads& uploads, uint32_t begin, uint32_t end,
                  std::vector<resources::Range>& parts, std::vector<resources::Range>* late = nullptr) const;
  uint64_t upload_parts(VkCommandBuffer cmd, const std::vector<resources::Range>& parts, const uint8_t* physical,
                        bool* ok = nullptr);
  // Copies in front. A copy outside the render passes ends the draws' pass, and the graphics card waits for all it
  // was given before. What no command since the last submit uses may be copied before all of them instead:
  // BufferUploads says which parts these are, and converted indices are always new, as long as each frame's are
  // submitted before end_frame. `front` gives the command buffer that is submitted in front of the draws' own, begun
  // when it is first asked for. With it set, every submit goes with close_front and BufferUploads::submitted.
  void set_front(std::function<VkCommandBuffer()> front) { front_ = std::move(front); }
  bool has_front() const { return bool(front_); }
  // upload_parts and upload_converted, in front. False when there is no command buffer: nothing was copied then.
  bool upload_in_front(const std::vector<resources::Range>& parts, const uint8_t* physical, bool* ok = nullptr);
  bool upload_converted_in_front(const Primitives& primitives, bool* ok = nullptr);
  // Guest physical [begin, end), written for one draw alone, in front. `end` goes up to a whole kOwnStep: the next
  // draw's vertices begin there, so what follows one another is one copy. False as above.
  static constexpr uint32_t kOwnStep = 16;
  bool upload_own_in_front(uint32_t begin, uint32_t end, const uint8_t* physical, bool* ok = nullptr);
  // Records what the commands after the copies in front wait for. `cmd` is the buffer `front` gave.
  void close_front(VkCommandBuffer cmd);
  // Whether upload_converted would record a copy now.
  bool converted_pending(const Primitives& primitives) const {
    const VkDeviceSize end = std::min<VkDeviceSize>(primitives.converted().size(), converted_.size);
    return end > converted_copied_;
  }
  // Whether before_draws would record a barrier now.
  bool pending() const { return pending_; }
  // Records what a compute shader's writes into [begin, end) of the guest buffer need: memory for them, and a barrier
  // after the draws that read it and the copies before. Outside a render pass. gpu_wrote after the writes are recorded.
  void before_gpu_write(VkCommandBuffer cmd, VkDeviceSize begin, VkDeviceSize end);
  // A resolve or another GPU copy wrote [begin, end) of the guest buffer in this command buffer: its write must
  // be visible to the draws after `before_draws`, and to the copies after it.
  void gpu_wrote() { pending_ = true; }
  // Records the copy of `size` bytes from `data` into the guest buffer at guest physical `address` (a resolve's
  // texels laid out as the guest's, D140). False when it is past the buffer or no upload buffer could be made.
  bool write_guest(VkCommandBuffer cmd, uint32_t address, const uint8_t* data, uint32_t size);

  // Records the copy of the converted indices `primitives` added since the last call of this frame. Returns the
  // bytes copied. False in `ok` when they do not fit in the converted buffer or an upload buffer could not be made.
  uint64_t upload_converted(VkCommandBuffer cmd, const Primitives& primitives, bool* ok = nullptr);

  // Records the barrier between the copies recorded so far and the draws, when there were copies. Outside a
  // render pass, before the draws that read what was copied.
  void before_draws(VkCommandBuffer cmd);

  // The copies recorded so far are in the submit with this point (of the queue given to create). Called after
  // every submit that holds copies.
  void submitted(uint64_t point);

  // Between frames, after the frame's submit and with Primitives::end_frame: the converted indices start again at
  // offset 0.
  void end_frame() { converted_copied_ = 0; }
  // After a submit: the parts of the guest buffer whose memory never came (backend::Binder::lost). What was copied there is
  // gone, and they get their memory again with the next copy.
  void take_lost(const std::function<void(uint32_t begin, uint32_t size)>& lost);

  // The index buffer of a host draw. False, with the reason, when it cannot be bound.
  bool index_binding(const HostDraw& draw, IndexBinding& out, IndexProblem* problem = nullptr) const;
  // Records vkCmdBindIndexBuffer for the binding when it is indexed.
  void bind(VkCommandBuffer cmd, const IndexBinding& binding) const;

  // The guest buffer as the shaders bind it: one storage buffer of the whole of guest memory.
  VkDescriptorBufferInfo guest_descriptor() const { return {guest_.handle, 0, guest_.size}; }
  // N07: the storage buffers the guest memory binding takes for a device's maxStorageBufferRange (1 from 512 MB,
  // 2 from 256 MB, else 4), and the descriptor of each part (guest_bytes over memory_parts, in address order).
  static uint32_t memory_parts(VkDeviceSize max_storage_buffer_range) {
    return max_storage_buffer_range >= (VkDeviceSize(512) << 20)   ? 1
           : max_storage_buffer_range >= (VkDeviceSize(256) << 20) ? 2
                                                                   : 4;
  }
  uint32_t memory_parts() const { return parts_; }
  VkDescriptorBufferInfo guest_descriptor(uint32_t part) const {
    const VkDeviceSize each = guest_.size / parts_;
    return {guest_.handle, each * part, each};
  }
  VkBuffer guest_buffer() const { return guest_.handle; }
  VkBuffer builtin_buffer() const { return builtin_.handle; }
  VkBuffer converted_buffer() const { return converted_.handle; }
  VkDeviceSize guest_bytes() const { return guest_.size; }
  // The part of it that has memory on the card.
  VkDeviceSize guest_memory() const { return pages_.empty() ? guest_.size : VkDeviceSize(bound_) * kPage; }

  struct Stats {
    uint64_t guest_bytes = 0;      // copied into the guest buffer
    uint64_t guest_copies = 0;     // regions of vkCmdCopyBuffer into it
    uint64_t converted_bytes = 0;  // copied into the converted buffer
    uint64_t own_buffers = 0;      // copies too large for the staging ring, through a buffer of their own
    uint64_t front_copies = 0;     // of them all, those in front of their submit
    uint64_t barriers = 0;         // barriers recorded
  };
  const Stats& stats() const { return stats_; }

 private:
  // Copies `size` bytes from `data` to `to` at `offset`, through the staging ring or a buffer of its own. `together`:
  // into the guest buffer, recorded at close_front with the others of the submit. A call of the driver for each costs
  // half a microsecond, and a frame of Guadalcanal has 210.
  bool copy(VkCommandBuffer cmd, VkBuffer to, VkDeviceSize offset, const uint8_t* data, VkDeviceSize size,
            bool together = false);
  uint64_t copy_parts(VkCommandBuffer cmd, const std::vector<resources::Range>& parts, const uint8_t* physical,
                      bool* ok, bool together = false);
  uint64_t copy_converted(VkCommandBuffer cmd, const Primitives& primitives, bool* ok);
  VkCommandBuffer open_front();  // the buffer of the copies in front, ready for copies
  bool make_guest(VkDeviceSize size);
  // Memory for [begin, end) of the guest buffer. New memory starts as zeros: `cmd` or the buffer in front of it fills
  // it. False when the card has none left.
  bool reach(VkCommandBuffer cmd, VkDeviceSize begin, VkDeviceSize end);
  void before_copies(VkCommandBuffer cmd);
  void before_writes(VkCommandBuffer cmd, VkPipelineStageFlags stage, VkAccessFlags access);
  void retire(bool wait_all);

  backend::Device* device_ = nullptr;
  backend::Allocator* allocator_ = nullptr;
  backend::Queue* queue_ = nullptr;
  backend::Staging staging_;
  backend::Buffer guest_;
  uint32_t parts_ = 1;  // memory_parts
  // A sparse guest buffer: the memory of each 2 MB of it, none where nothing was written. Empty: it is not sparse.
  static constexpr VkDeviceSize kPage = VkDeviceSize(2) << 20;
  std::vector<backend::Allocation> pages_;
  std::vector<bool> there_;  // its memory was asked for (`reach`), and not lost since
  VkMemoryRequirements page_needs_{};
  uint32_t bound_ = 0;
  backend::Buffer builtin_;
  backend::Buffer converted_;
  VkDeviceSize converted_copied_ = 0;  // bytes of the frame's converted indices copied so far

  // The hazards of the buffers: draws may read them (`read_`), and copies were recorded with no barrier after
  // them (`pending_`). A copy after either needs a barrier first; a draw after a copy needs one too.
  bool read_ = false;
  bool pending_ = false;
  std::function<VkCommandBuffer()> front_;
  bool front_open_ = false;  // the barrier before the copies in front of this submit is recorded
  std::vector<VkBufferCopy> together_;  // the copies of this submit that close_front records in one call
  VkBuffer together_from_ = VK_NULL_HANDLE;

  // Upload buffers of their own, for copies the staging ring refused, until the submit that read them passed.
  struct Own {
    backend::Buffer buffer;
    uint64_t point;  // 0 until submitted
  };
  std::vector<Own> own_;
  Stats stats_;
};

}  // namespace bf::render::draw
