// Full screen passes over the scene: a triangle that covers a target, a pixel shader, one to four textures and push
// constants. The motion blur and the depth of field while aiming (../dof) are made of them.
//
// Host C++20 on port/renderer/backend, nothing of the game. One thread, that of the frame's command buffer. What is
// recorded in one frame is known to be submitted by the next one (every frame ends with a submit), so begin() gives the
// descriptor sets and the images of the frames before the queue's last point, and they are used again or freed once the
// queue passed it.
#pragma once
#include <cstdint>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

#include "../../backend/backend.h"

namespace bf::render::features::motion {

namespace backend = bf::render::backend;

// An image a pass reads or writes, and where its last use left it: one of our own, or a target of the game's.
struct ScreenImage {
  VkImage image = VK_NULL_HANDLE;
  VkImageView attachment = VK_NULL_HANDLE, sampled = VK_NULL_HANDLE;
  VkFormat format = VK_FORMAT_UNDEFINED;
  VkImageAspectFlags aspects = VK_IMAGE_ASPECT_COLOR_BIT;
  uint32_t width = 0, height = 0;
  VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
  VkPipelineStageFlags stages = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
  VkAccessFlags access = 0;
  uint32_t layer = 0;  // of the image
};

enum class ScreenUse : uint8_t {
  kSample,
  kDraw,
  kCopyFrom,
  kCopyTo,
  kStorage
};  // the last: written by a compute shader

// An image of our own.
struct OwnImage : ScreenImage {
  backend::Image memory;
};

struct ScreenProgram {
  const char* name = "";
  const uint32_t* pixel = nullptr;  // SPIR-V
  size_t pixel_bytes = 0;
  static constexpr uint32_t kTextures = 4;
  uint32_t textures = 0;            // at bindings 1 to 4 of set 0
  bool linear[kTextures] = {};              // sampled linearly, else the nearest texel; clamped to the edge
  uint32_t push_bytes = 0;          // at most 128
  bool over = false;                // drawn over the target by the source's alpha, the target's alpha kept
  VkFormat second = VK_FORMAT_UNDEFINED;  // of a second target, at location 1
};

class ScreenPasses {
 public:
  ScreenPasses() = default;
  ScreenPasses(const ScreenPasses&) = delete;
  ScreenPasses& operator=(const ScreenPasses&) = delete;
  ~ScreenPasses() { destroy(); }

  // `vertex` is the SPIR-V of the triangle (kScreenVs). The allocator is the caller's and outlives this.
  bool create(backend::Device& device, backend::Allocator& allocator, const uint32_t* vertex, size_t vertex_bytes,
              std::string* error);
  // Waits for the GPU, then frees everything. The caller's OwnImages must be retired before.
  void destroy();
  bool ready() const { return device_ != nullptr; }
  backend::Device& device() { return *device_; }
  // Called with the view of an image of our own before it is destroyed, for whoever else made something of it.
  void set_before_free(void (*call)(void* context, VkImageView view), void* context) {
    before_free_ = call;
    before_free_context_ = context;
  }

  // Adds a program, and says its number; -1 on failure.
  int add(const ScreenProgram& program, std::string* error);
  // Its pipeline for a target's format, made on first use. False when it cannot be made.
  bool prepare(int program, VkFormat format);

  // Before the first pass of a frame.
  void begin();
  // Nothing recorded is waited for any more: frees what is left when the queue passed it. For a feature that is off:
  // once a frame until it answers true.
  bool drained();

  // An image of our own of this size and format; what it held before is let go when it was another.
  bool make(OwnImage& out, uint32_t width, uint32_t height, VkFormat format, VkImageUsageFlags usage, const char* name);
  void retire(OwnImage& image);

  // The barriers that take each image from its last use to the next, in one command.
  void use(VkCommandBuffer cmd, std::initializer_list<std::pair<ScreenImage*, ScreenUse>> uses);
  void copy(VkCommandBuffer cmd, const ScreenImage& from, const ScreenImage& to);
  // A pass into the first `width` x `height` pixels of the target, whose use is kDraw; the inputs' is kSample.
  // `keep`: the pass does not write every pixel, or blends. False: nothing was recorded.
  // `second`: the second target of a program that has one, of the first one's size.
  bool draw(VkCommandBuffer cmd, int program, const ScreenImage& target, uint32_t width, uint32_t height,
            std::initializer_list<const ScreenImage*> inputs, const void* push, bool keep,
            const ScreenImage* second = nullptr);

  struct Stats {
    uint64_t passes = 0, sets = 0, pipelines = 0, images = 0;
  };
  const Stats& stats() const { return stats_; }

 private:
  struct Set {
    VkDescriptorSet set = VK_NULL_HANDLE;
    uint64_t point = 0;    // the submit after its last use; 0: not known yet
    bool in_use = false;   // recorded since the last begin
  };
  struct Program {
    ScreenProgram info;
    VkShaderModule pixel = VK_NULL_HANDLE;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    std::vector<std::pair<VkFormat, VkPipeline>> pipelines;  // a null one could not be made
    std::vector<Set> sets;
  };
  struct Retired {
    OwnImage image;
    uint64_t point = 0;
    bool in_use = true;
  };
  VkPipeline pipeline(Program& program, VkFormat format);
  VkDescriptorSet take_set(Program& program);
  void free_image(OwnImage& image);
  bool free_retired();

  backend::Device* device_ = nullptr;
  backend::Allocator* allocator_ = nullptr;
  VkShaderModule vertex_ = VK_NULL_HANDLE;
  VkSampler point_ = VK_NULL_HANDLE, linear_ = VK_NULL_HANDLE;
  std::vector<VkDescriptorPool> pools_;
  uint32_t pool_left_ = 0;
  std::vector<Program> programs_;
  std::vector<Retired> retired_;
  void (*before_free_)(void* context, VkImageView view) = nullptr;
  void* before_free_context_ = nullptr;
  Stats stats_;
};

// The SPIR-V of the triangle that covers a target, for ScreenPasses::create.
const uint32_t* screen_vertex_shader(size_t& bytes);

}  // namespace bf::render::features::motion
