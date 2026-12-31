// The picture of a frame composed into the window's image (task T-0210, docs/renderer-feature-present.md): the front
// buffer through the guest's gamma ramp at its own size (D36), then letterboxed into the target and scaled by the
// chosen filter (D115), or stretched. NativeXRenderer's ComposePicture, DisplayGamma::Apply and Scaling::Apply
// (renderer.cpp, gamma.cpp, scaling.cpp; MIT, Copyright (c) 2026 Gustavo Garcia), with its passes (passes.h) and the
// resolve copies of T-0041 (port/renderer/draw/src/blit.h: kColorScaled is NativeXRenderer's stretch, kColor its copy
// of NIS's output).
//
// With less memory moved (docs/r2d/temporal.md, "Ramp and enlarging"). The same bytes in the window:
// - It is cleared only where the picture leaves bars, in the render pass that draws the picture.
// - A picture that is neither scaled, sharpened nor filtered goes through the ramp straight into it.
// - NIS writes its image itself where it may (PassTarget::storage), and no copy follows.
// Not the same bytes, and therefore for small cards alone (ChainConfig::ten_bits):
// - The picture behind the ramp's table has 10 bits a channel in place of 16 bit floats, so half of the memory. The
//   table has 10 bits too, so it holds each number exactly, where a float is cut off. For that alone one byte in 15 of
//   a frame of the game is a step of 255 away then, at night one in 70, and one in 15,000 more than a step. The
//   piecewise ramp of the 10 bit front buffers is finer than that and keeps the floats, as does the picture between
//   EASU and RCAS: with 10 bits there a smooth dark sky gets lines.
// BF_RENDER_CHAIN=floats or ten chooses for every card. original (ChainConfig::as_original): every pass, image and format
// as NativeXRenderer has them.
//
// Host C++20 with the Vulkan headers. Nothing of ReXGlue, NativeXRenderer or DiligentCore. One thread at a time.
#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "../../../backend/backend.h"
#include "../../../draw/src/blit.h"
#include "passes.h"
#include "rules.h"

namespace bf::render::present {

// The guest's front buffer as Present reads it: a view of its host texture's level 0 in
// VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, its size in texels, its guest format and the swizzle of its fetch constant.
struct FrontBuffer {
  VkImageView view = VK_NULL_HANDLE;
  uint32_t width = 0, height = 0;
  uint32_t guest_format = 0;  // the fetch constant's word 1 & 0x3F
  uint32_t swizzle = 0 | 1 << 3 | 2 << 6 | 3 << 9;  // (word 3 >> 1) & 0xFFF
};

struct ChainConfig {
  Filter filter = Filter::kBilinear;  // native_x_renderer_scaling
  float sharpness = -1.0f;            // native_x_renderer_sharpness
  NisArch nis_arch = NisArch::kNvidia;
  bool as_original = false;           // every pass, image and format as NativeXRenderer has them
  bool ten_bits = false;              // the picture behind the ramp has half of the memory (small_card)
};

// A chip in a processor, or a card with no more than 4 GB of its own: what moves less memory counts there.
bool small_card(const backend::Device& device);

// A pass of another feature over the whole picture, after the ramp and before the scaling, at the front buffer's size
// (NativeXRenderer's ScreenComfort::Apply in ComposePicture; docs/r2d/hud.md). Everything is called by the thread that
// composes.
class PictureFilter {
 public:
  virtual ~PictureFilter() = default;
  // Asked at each frame with a picture. False: nothing is recorded and the picture goes on as it is.
  virtual bool wanted() = 0;
  // Records its passes into `cmd`, outside a render pass. `picture` is a view of an RGBA16F or an A2B10G10R10 image of
  // `size` in VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, and `number` that image's (backend::Image::serial), for what is
  // kept with it: a later picture's view can have this one's handle. Returns the view that takes its place, of the same size and
  // layout and of floats or 10 bits, to be read by a fragment or a compute shader; or VK_NULL_HANDLE when it could not.
  virtual VkImageView apply(backend::Device& device, backend::Allocator& allocator, VkCommandBuffer cmd,
                            VkImageView picture, uint64_t number, Size size) = 0;
  // What was recorded since the last close is in the submit with `point` of the graphics queue.
  virtual void close(uint64_t point) { (void)point; }
  // The GPU is done with every frame, and the device goes after this. It may start again with another one.
  virtual void destroy() {}
};

class Chain {
 public:
  Chain() = default;
  Chain(const Chain&) = delete;
  Chain& operator=(const Chain&) = delete;
  ~Chain() { destroy(); }

  // `upload` makes NIS's coefficient textures at the start. NIS wanted on a GPU that cannot run it is FSR 1, as in
  // NativeXRenderer (D158); nis_runs says whether it can, for the menu's row.
  bool create(backend::Device& device, backend::Allocator& allocator, backend::CommandPool& upload,
              const ChainConfig& config, std::string* error);
  // The GPU must be done with every frame.
  void destroy();

  // The guest's ramp as the graphics system reports it now; uploaded at the next compose when the guest wrote it and it
  // differs (DisplayGamma::Update). Without a call the picture is presented without the ramp, as NativeXRenderer does
  // when the graphics system cannot report it, and then the scaling filter is not used either.
  void set_ramp(const GammaRamp& ramp);

  // The filter of the picture, null for none. It must live longer than the chain. Without the ramp's pass it is not used.
  void set_filter(PictureFilter* filter) { filter_ = filter; }

  // Another scaling filter or sharpness while playing, from the next compose on (NativeXRenderer's D952): the passes of
  // every filter are there from the start. False when both are as they were asked last.
  bool set_scaling(Filter filter, float sharpness);
  // ChainConfig::ten_bits from the next compose on.
  void set_ten_bits(bool on) { config_.ten_bits = on; }

  // The place of the picture on the target from the next compose on, in place of the whole of it: it may be wider than the
  // target and begin left of it (a view over several monitors, port/platform/screens/row.h). Null: the whole target.
  void set_area(const Rect* area) { area_ = area ? std::optional<Rect>(*area) : std::nullopt; }

  // Composes the frame into `target` (in VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, the window's size): black, then the
  // picture letterboxed in it. `front` null: black only. Records into `cmd` outside a render pass; the target stays
  // in its layout.
  void compose(VkCommandBuffer cmd, const FrontBuffer* front, const PassTarget& target);

  // The commands recorded since the last close are in the submit with `point`.
  void close(uint64_t point);

  // Where the picture went in the last compose (g_present_area).
  const Rect& present_area() const { return present_area_; }
  const Sharpening& sharpening() const { return sharpening_; }
  Passes& passes() { return passes_; }
  bool nis_runs() const { return passes_.nis_runs(); }
  const std::string& nis_error() const { return passes_.nis_error(); }
  Filter filter() const { return used_; }  // the one in use
  // Whether a compute pass would write the window's image itself, if it had VK_IMAGE_USAGE_STORAGE_BIT.
  bool wants_storage() const { return !original_ && used_ == Filter::kNis && sharpening_.active; }

  struct Stats {
    uint64_t frames = 0, gamma = 0, scaled = 0, stretched = 0, black = 0, ramp_uploads = 0, filtered = 0;
    uint64_t straight = 0;  // through the ramp into the window, with nothing between
    uint64_t stored = 0;    // into the window's image by NIS itself
  };
  const Stats& stats() const { return stats_; }

 private:
  // An image of the chain: a render target or a storage image (NIS), and sampled, with its layout.
  struct Owned {
    backend::Image image;
    VkImageView view = VK_NULL_HANDLE;
    Size size;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkImageUsageFlags usage = 0;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    uint64_t used = 0;  // the compose that asked for it last (stats_.frames)
  };
  void choose_scaling();  // from config_
  bool ensure(Owned& owned, Size size, VkFormat format, VkImageUsageFlags usage);
  void transition(VkCommandBuffer cmd, Owned& owned, VkImageLayout layout);
  void release(Owned& owned);
  // The images that no compose asked for in a while are let go: another filter or another size of the picture.
  void let_go();
  // Whether the filter has anything to do between these sizes (the first lines of Scaling::Apply).
  bool scales(Size in, Size out) const;
  // The ramp texture brought up to date (DisplayGamma::Update). False when there is no ramp.
  bool update_ramp(VkCommandBuffer cmd);
  // Scaling::Apply: false when it does not apply, and the caller stretches.
  bool scale(VkCommandBuffer cmd, VkImageView source, Size in, const PassTarget& target, const Rect& to);
  void clear_window(VkCommandBuffer cmd, const PassTarget& target);

  backend::Device* device_ = nullptr;
  backend::Allocator* allocator_ = nullptr;
  ChainConfig config_;  // as asked
  bool original_ = false;
  // Whether the picture behind the ramp's table has 10 bits: always (BF_RENDER_CHAIN=ten), never (floats, original, or
  // the card cannot), or as config_.ten_bits says.
  enum class Ten : uint8_t { kNever, kAlways, kAsked } ten_ = Ten::kNever;
  Filter used_ = Filter::kBilinear;
  PictureFilter* filter_ = nullptr;
  Sharpening sharpening_;
  Passes passes_;
  draw::Blitter blitter_;
  std::optional<GammaRamp> reported_;    // the ramp last reported by the graphics system
  GammaRamp ramp_;                       // the ramp of the texture (NativeXRenderer's ramp_)
  std::optional<uint64_t> uploaded_version_;
  bool ramp_valid_ = false;              // the texture holds a ramp
  Owned ramp_image_;                     // 256 x 4 of R32_UINT
  backend::Buffer ramp_staging_[3];
  uint64_t ramp_staging_point_[3] = {};
  uint32_t ramp_staging_next_ = 0;
  Owned gamma_;                          // the front buffer after the ramp, at its size
  std::array<Owned, 3> intermediates_;  // the passes take them in turn
  struct Retired {
    backend::Image image;
    VkImageView view;
    uint64_t point;
  };
  std::vector<Owned> released_;          // since the last close
  std::vector<Retired> retired_;
  Rect present_area_;
  std::optional<Rect> area_;
  Stats stats_;
};

}  // namespace bf::render::present
