// The post antialiasing of the finished scene on our layer (task T-0211, row 8 of docs/renderer-parity.md): FXAA,
// SMAA Low to Ultra and CMAA 2 on the scene copy, as NativeXRenderer's Antialiasing does them (Reborn 0.4.8.12,
// 11530c90: aa.h, aa.cpp, cmaa_shaders.h; MIT, Copyright (c) 2026 Gustavo Garcia), on our Vulkan backend.
//
// At the scene copy (the resolve whose caller is 0x82586834, frame_points.h) the resolved texture is antialiased in
// place: a copy of it is taken, the method's passes run on the copy, and the last pass writes the texture again. So
// everything that samples it next (the composite) sees the antialiased scene, before the HUD is drawn. That copy of the
// whole picture is a quarter to a half of the card's time of a method. In the game the resolve writes our image instead
// of the texture (`input`), and the copy is not needed: the same picture, for less than NativeXRenderer's takes.
//
// The shaders are NativeXRenderer's text, with SMAA's (MIT style) and its GLSL port of Intel's CMAA 2 (Apache 2.0),
// compiled by shaders.py into aa_spirv.inc. Each pass is drawn as NativeXRenderer's DiligentCore draws it: one
// triangle over a viewport flipped in y (its D19), the samplers of its CreatePass, the targets cleared where its Draw
// clears them, the textures of its EnsureTextures in the same formats, two sets of them kept by size (its D141).
//
// Host C++20 with the Vulkan headers. Nothing of the game, ReXGlue, NativeXRenderer or DiligentCore. One thread at a
// time.
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "../../backend/backend.h"

namespace bf::render::features::aa {

enum class Mode : uint8_t { kOff, kFxaa, kSmaa, kCmaa };

// A method by its name, as NativeXRenderer's Antialiasing::ParseMode reads native_x_renderer_antialiasing: "off",
// "fxaa", "smaa", "smaa_low", "smaa_medium", "smaa_high", "smaa_ultra", "cmaa", "cmaa_low", "cmaa_medium",
// "cmaa_ultra". Any other name is SMAA High (`known` false, which NativeXRenderer logs).
struct Setting {
  Mode mode = Mode::kOff;
  uint32_t smaa_preset = 2;      // SMAA_PRESET_LOW, MEDIUM, HIGH, ULTRA: 0 to 3
  float cmaa_threshold = 0.07f;  // CMAA 2's edge threshold: Low 0.15, Medium 0.10, High 0.07, Ultra 0.05
  bool known = true;
};
Setting parse_setting(std::string_view name);
const char* mode_name(Mode mode);  // NativeXRenderer's ModeName

// The image a pass antialiases: slice 0 of a 2D colour image with VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT and
// VK_IMAGE_USAGE_TRANSFER_SRC_BIT, a 2D view of that slice with no swizzle, and where its last use left it (the
// layout, the stages and the access of that use). apply leaves it written as a colour attachment and says so here.
struct Image {
  VkImage image = VK_NULL_HANDLE;
  VkImageView view = VK_NULL_HANDLE;
  VkFormat format = VK_FORMAT_UNDEFINED;
  uint32_t width = 0, height = 0;
  VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
  VkPipelineStageFlags stages = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
  VkAccessFlags access = 0;
};

class Antialiasing {
 public:
  Antialiasing() = default;
  Antialiasing(const Antialiasing&) = delete;
  Antialiasing& operator=(const Antialiasing&) = delete;
  ~Antialiasing() { destroy(); }

  // The method's shaders, pipelines and lookup textures (NativeXRenderer's Initialize). The device must have dynamic
  // rendering. False when something could not be made: then nothing is antialiased (`error` says why).
  bool create(backend::Device& device, backend::Allocator& allocator, const Setting& setting, std::string* error);
  // Asks for every pipeline of the method for an image of this format, for the workers to make before
  // (backend/pool.h).
  static void rehearse(backend::Device& device, backend::Allocator& allocator, const Setting& setting, VkFormat format);
  // Frees everything. The GPU must be done with every application.
  void destroy();
  const Setting& setting() const { return setting_; }

  // Records the method into `cmd`, outside any render pass (NativeXRenderer's Apply). False when nothing was
  // recorded: the method is off, the image is empty, or its pipeline or textures could not be made.
  bool apply(VkCommandBuffer cmd, Image& image);

  // The same without the copy of the image. The caller has the picture written into this image of ours, as a colour
  // attachment, and says in it where that left it. apply_input then makes the antialiased picture in the image itself,
  // of which nothing is kept. nullptr when nothing can be antialiased: the picture goes where it always goes. An input
  // is good for one apply_input, in the same command buffer or a later one, before the next frame_end.
  Image* input(uint32_t width, uint32_t height, VkFormat format);
  bool apply_input(VkCommandBuffer cmd, Image& image);
  // Once a frame (at Present): sets made again for another size are freed when the GPU is past their last use.
  void frame_end();

  struct Stats {
    uint64_t applied = 0, skipped = 0;
    uint64_t without_copy = 0;  // of those applied, from an input
    uint32_t sets_made = 0;  // texture sets made (NativeXRenderer's TakeMade, D141)
    uint32_t pipelines = 0;
    uint32_t failed_pipelines = 0;
  };
  const Stats& stats() const { return stats_; }

 private:
  // A full screen pass: its descriptor layout, pipeline layout and the pipelines by target format.
  struct Pass {
    VkShaderModule vertex = VK_NULL_HANDLE, pixel = VK_NULL_HANDLE;
    uint32_t layout_index = 0;  // into layouts_
    const char* name = "";
    std::map<VkFormat, VkPipeline> pipelines;  // VK_NULL_HANDLE: it failed, not tried again
  };
  struct Compute {
    VkShaderModule module = VK_NULL_HANDLE;
    uint32_t layout_index = 0;
    const char* name = "";
    VkPipeline pipeline = VK_NULL_HANDLE;
  };
  struct Layout {
    VkDescriptorSetLayout set = VK_NULL_HANDLE;
    VkPipelineLayout pipeline = VK_NULL_HANDLE;
  };
  // NativeXRenderer's Textures: at one image size and format, the copy of the input, SMAA's edges and weights, or
  // CMAA 2's edges, list heads, changed pixels and lists, their descriptor sets and constants.
  struct ImageSet {
    backend::Image image;
    VkImageView view = VK_NULL_HANDLE;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
  };
  struct TextureSet {
    uint32_t width = 0, height = 0;
    VkFormat format = VK_FORMAT_UNDEFINED;
    ImageSet color, edges, weights, heads, resolved;
    Image input;  // `color`, with where its last use left it
    backend::Buffer candidates, items, locations;
    uint32_t candidates_max = 0, items_max = 0, locations_max = 0;
    backend::Buffer constants;       // rt_metrics (16 bytes)
    backend::Buffer cmaa_constants;  // CmaaConstants (32 bytes)
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet sets[8] = {};  // by SetIndex
    uint64_t used = 0;             // the application that used it last (0: never)
    bool made = false;
  };
  enum SetIndex : uint32_t { kSmaaEdges, kSmaaWeights, kOutput, kCmaaEdges, kCmaaArgs, kCmaaProcess, kCmaaApply };

  bool make_layouts(std::string* error);
  bool make_modules(std::string* error);
  VkPipeline graphics(Pass& pass, VkFormat format);
  bool make_passes(VkFormat format);  // the method's pixel shader passes, for an image of this format
  bool make_compute(Compute& compute, std::string* error);
  // The pipelines and the set for an image of this size and format; nullptr when one cannot be made.
  TextureSet* prepare(uint32_t width, uint32_t height, VkFormat format);
  TextureSet* ensure_set(uint32_t width, uint32_t height, VkFormat format);
  bool make_set(TextureSet& set);
  void free_set(TextureSet& set);
  bool make_image(ImageSet& out, uint32_t width, uint32_t height, VkFormat format, VkImageUsageFlags usage);
  bool write_sets(TextureSet& set);
  void upload_lookups(VkCommandBuffer cmd);
  void draw(VkCommandBuffer cmd, Pass& pass, VkPipeline pipeline, VkDescriptorSet set, VkImageView target,
            uint32_t width, uint32_t height, bool clear);
  // The method's passes, from the set's input into the image.
  void passes(VkCommandBuffer cmd, TextureSet& set, Image& image);
  void apply_cmaa(VkCommandBuffer cmd, TextureSet& set);

  backend::Device* device_ = nullptr;
  backend::Allocator* allocator_ = nullptr;
  Setting setting_;
  VkSampler linear_ = VK_NULL_HANDLE, point_ = VK_NULL_HANDLE;
  std::vector<Layout> layouts_;
  Pass smaa_edges_, smaa_weights_, output_;
  Compute cmaa_edges_, cmaa_args_, cmaa_process_, cmaa_apply_;
  // SMAA's lookup textures, uploaded at the first application.
  ImageSet area_, search_;
  backend::Buffer area_upload_, search_upload_;
  bool lookups_uploaded_ = false;
  // CMAA 2's counters and indirect arguments, set to zero at the first application.
  backend::Buffer cmaa_control_, cmaa_indirect_;
  bool cmaa_zeroed_ = false;
  TextureSet sets_[2];
  uint64_t uses_ = 0;
  TextureSet* waiting_ = nullptr;  // whose input was given out last
  // Sets made again while a frame could still use them: freed at a later frame_end once the queue passed `point`.
  struct Retired {
    TextureSet set;
    uint32_t frames = 0;  // frame_end calls since it was retired
    uint64_t point = 0;   // the queue's mark taken at the second frame_end after
  };
  std::vector<Retired> retired_;
  Stats stats_;
};

}  // namespace bf::render::features::aa
