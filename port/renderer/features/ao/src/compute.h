// What the ambient occlusion and the global illumination (task T-0212) need of our Vulkan backend: programs with
// NativeXRenderer's bindings, working images, descriptor sets for one frame at a time, and the constants. Host C++20
// on port/renderer/backend; nothing of NativeXRenderer, DiligentCore, ReXGlue or the game.
//
// NativeXRenderer draws its passes through DiligentCore (gtao.cpp and ssgi.cpp: CreateComputePass, Dispatch,
// EnsureImages). The same is written here on Vulkan directly:
//   - a program's set 0 is binding 0, the constant block (a dynamic uniform buffer), then its textures and images in
//     the bindings its GLSL names (../shaders). A texture has the immutable sampler NativeXRenderer gives it: point or
//     linear filtering, clamped (DiligentCore's SamplerDesc defaults otherwise: lod 0 to FLT_MAX, no anisotropy).
//   - working images stay in VK_IMAGE_LAYOUT_GENERAL. After a dispatch one memory barrier makes its writes visible to
//     the next pass, copy and draw (DiligentCore's state transitions do the same per resource), but not between passes
//     that read nothing of each other (After::kNothing): those run at once.
//   - descriptor sets and constants come from a ring of pools, one a frame. The constants are written straight into
//     memory the GPU reads, in a part of the buffer that belongs to the frame's pool, so no copy and no barrier.
//   - images that are replaced (a new picture size) are destroyed once the GPU is past their last use.
//
// The work is recorded into the frame's command buffer, which our draw path submits later. A pool or image used in
// one frame is known to be submitted by the next one (every frame ends with a submit, HostSession::end_frame), so at
// each begin() the last frame's uses get the queue's last point as theirs.
#pragma once
#include <cstdint>
#include <initializer_list>
#include <map>
#include <string>
#include <vector>

#include "../../../backend/backend.h"
#include "../../api/gpu_parts.h"

namespace bf::render::features::ao {

namespace backend = bf::render::backend;

struct Code {
  const uint32_t* words = nullptr;
  size_t bytes = 0;
};

// What a binding after the constants holds.
enum class Slot : uint8_t {
  kPoint,   // a texture with a point clamp sampler (gtao.cpp PointClamp)
  kLinear,  // a texture with a linear clamp sampler (ssgi.cpp LinearClamp)
  kImage,   // a storage image
  kInput,   // of a full screen pass: the target it draws into, read at the pixel that is drawn (Targets::pass_in_place)
};

// How a full screen pass writes the colour target. Alpha is the game's and never written (COLOR_MASK_RGB), but for kAll.
enum class Blend : uint8_t {
  kNone,      // the value as it is
  kMultiply,  // destination times source: the scene times the occlusion (gtao.cpp ApplyPass)
  kAll,       // the value as it is, alpha too: into an image that holds nothing yet (Targets::pass_beside)
};

// What comes after a compute pass.
enum class After : uint8_t {
  kBarrier,  // work that reads what this pass, or one before it, wrote
  kNothing,  // a pass that reads nothing this one writes, and writes nothing this one uses
};

// A view to bind and the layout it is in.
struct View {
  VkImageView view = VK_NULL_HANDLE;
  VkImageLayout layout = VK_IMAGE_LAYOUT_GENERAL;
};

class Work;

// One program: its set layout, pipeline layout and pipeline (a graphics program: one per render pass).
class Program {
 public:
  bool compute(Work& work, Code code, std::initializer_list<Slot> slots, const char* name);
  bool graphics(Work& work, Code vertex, Code pixel, std::initializer_list<Slot> slots, Blend blend, const char* name);
  void destroy();
  bool ready() const { return layout_ != VK_NULL_HANDLE; }
  // A graphics program's pipeline for a pass, made at the first call.
  VkPipeline pipeline_for(VkRenderPass pass, uint32_t samples);

 private:
  friend class Work;
  bool make_layouts(Work& work, std::initializer_list<Slot> slots);

  Work* work_ = nullptr;
  std::string name_;
  std::vector<Slot> slots_;
  VkDescriptorSetLayout set_layout_ = VK_NULL_HANDLE;
  VkPipelineLayout layout_ = VK_NULL_HANDLE;
  VkPipeline pipeline_ = VK_NULL_HANDLE;  // compute
  VkShaderModule vertex_ = VK_NULL_HANDLE, pixel_ = VK_NULL_HANDLE;
  Blend blend_ = Blend::kNone;
  std::map<VkRenderPass, VkPipeline> pipelines_;  // graphics
};

// A working image (2D, one layer) in the general layout, with a view of all its mips, a view of mip 0 alone and a
// view of each mip for storage.
struct Texture {
  backend::Image image;
  VkImageView all = VK_NULL_HANDLE;
  VkImageView mip0 = VK_NULL_HANDLE;
  std::vector<VkImageView> mips;
  uint32_t width = 0, height = 0;
  explicit operator bool() const { return image.handle != VK_NULL_HANDLE; }
  View general() const { return {all, VK_IMAGE_LAYOUT_GENERAL}; }
  View first() const { return {mip0, VK_IMAGE_LAYOUT_GENERAL}; }
  View level(uint32_t mip) const { return {mip < mips.size() ? mips[mip] : VK_NULL_HANDLE, VK_IMAGE_LAYOUT_GENERAL}; }
};

class Work {
 public:
  Work() = default;
  Work(const Work&) = delete;
  Work& operator=(const Work&) = delete;
  ~Work() { destroy(); }

  // `constant_bytes` is the largest constant block; `regions` how many blocks a frame writes in all.
  bool create(backend::Device& device, uint32_t constant_bytes, uint32_t regions, std::string* error);
  // Waits for the GPU, then frees everything this made. The programs are destroyed by their owners first.
  void destroy();
  bool ready() const { return device_ != nullptr; }
  backend::Device& device() { return *device_; }
  VkSampler point() const { return point_; }
  VkSampler linear() const { return linear_; }

  // The start of a frame's work, once a frame by the one owner: the earlier frames' pools and retired images get
  // the queue's last point (their commands were submitted by now), and this frame's pool is ready. False when no
  // pool could be had (nothing is recorded then).
  bool begin(VkCommandBuffer cmd);

  // A working image, recorded into the general layout, with views of each mip. `storage`: the shaders write it
  // (else it is only copied into and sampled, as the copy of a colour target whose format may not be storable). `more`
  // is usage beside that (a render target).
  bool make(VkCommandBuffer cmd, Texture& out, VkFormat format, uint32_t width, uint32_t height, uint32_t mips,
            const char* name, bool storage = true, VkImageUsageFlags more = 0);
  // The image goes once the GPU is past this frame (the frame of the last begin).
  void retire(Texture& texture);

  // The constant blocks of the passes that follow, block i at region i. Several writes a frame each get blocks of their
  // own. False when the frame's blocks are used up.
  bool write_constants(std::initializer_list<std::pair<const void*, uint32_t>> blocks);

  // A compute pass: its set (the constants of `region`, then `views` in its slots' order), then groups_x x groups_y
  // groups, then the barrier that shows its writes, and those of every pass since the last barrier, to what comes next
  // (After). False when a view is missing or no set could be had.
  bool dispatch(VkCommandBuffer cmd, Program& program, uint32_t region, std::initializer_list<View> views,
                uint32_t groups_x, uint32_t groups_y, After after = After::kBarrier);
  // A full screen triangle in `pass` (begun by the caller, its attachments of `samples` samples) with the viewport and
  // scissor of the rectangle.
  bool draw(VkCommandBuffer cmd, Program& program, VkRenderPass pass, uint32_t region,
            std::initializer_list<View> views, int32_t x, int32_t y, uint32_t width, uint32_t height,
            uint32_t samples = 1);

  // The barrier after work outside a shader (a copy into a working image): its writes visible to the shaders.
  void after_transfer(VkCommandBuffer cmd);

  uint32_t region_bytes() const { return region_bytes_; }

  // Told after each pass is recorded, for a test that times them one by one.
  class Timer {
   public:
    virtual ~Timer() = default;
    virtual void passed(VkCommandBuffer cmd, const std::string& name) = 0;
  };
  void set_timer(Timer* timer) { timer_ = timer; }
  // Told where the parts of the effects begin and end; null: nobody.
  void set_parts(PartTimer* parts) { parts_ = parts; }
  PartTimer* parts() const { return parts_; }

 private:
  friend class Program;
  VkDescriptorSet set_for(Program& program, std::initializer_list<View> views);
  // The dynamic offset of a region of the last write_constants. False when there is none.
  bool offset_of(uint32_t region, uint32_t& offset) const;

  backend::Device* device_ = nullptr;
  Timer* timer_ = nullptr;
  PartTimer* parts_ = nullptr;
  backend::Allocator allocator_;
  VkSampler point_ = VK_NULL_HANDLE, linear_ = VK_NULL_HANDLE;
  backend::Buffer constants_;  // host visible: kPools parts of regions_ blocks
  uint32_t region_bytes_ = 0, regions_ = 0;
  uint32_t first_region_ = 0, next_region_ = 0;  // of the frame's part: the last write's first block, the next free one

  // The ring of descriptor pools, one a frame: `point` 0 while its frame is not known to be submitted.
  struct Pool {
    VkDescriptorPool pool = VK_NULL_HANDLE;
    uint64_t point = 0;
    bool used = false;
  };
  static constexpr uint32_t kPools = 4;
  Pool pools_[kPools];
  uint32_t current_ = 0;
  bool begun_ = false;

  struct Retired {
    Texture texture;
    uint64_t point = 0;  // 0: used in the current frame, not submitted yet
  };
  std::vector<Retired> retired_;
};

}  // namespace bf::render::features::ao
