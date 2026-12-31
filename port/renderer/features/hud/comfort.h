// The screen's comfort (docs/r2d/hud.md): the picture's colours for players who do not see all of them, and the
// limiter of flashing lights. One full screen pass on the picture after the guest's gamma ramp and before it is scaled
// into the window; the menus of Reborn are drawn after it.
//
//   Colours: a 3 x 3 matrix in linear light, made by Reborn from its colour vision setting and the strength.
//   Flashes: the picture is measured in 16 x 9 tiles. Each tile keeps a reference that falls with the picture at once
//     and rises no faster than a set rate; a tile brighter than its reference by more than an allowance is scaled down.
//     So a flash becomes a slow swell, and a darkening is never slowed. The gains are smoothed between the tiles.
//
// With both off nothing is recorded, and the pictures it made are given back. The program's workers make the pipelines when
// one is first on, and the picture stays as it is until they are there.
//
// From NativeXRenderer 0.4.8.12 (screen_comfort.cpp, its D1201 and D1211): MIT, Copyright (c) 2026 Gustavo Garcia. The
// shaders are its own (comfort_spirv.inc, shaders.py), with the constants as push constants.
#pragma once

#include <cstdint>
#include <vector>

#include "../../backend/pool.h"
#include "../present/src/chain.h"

namespace bf::render::features::hud {

inline constexpr uint32_t kComfortTilesX = 16, kComfortTilesY = 9;

class Comfort final : public present::PictureFilter {
 public:
  struct Wish {
    int level = 0;  // of the limiter: 0 off, 1 reduced, 2 minimal
    bool colour = false;
    float matrix[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};  // rows; the identity without `colour`
  };
  // `wish` is asked once a frame, `clock` (seconds, never set back) when the limiter is on; null: the steady clock.
  explicit Comfort(Wish (*wish)(), double (*clock)() = nullptr) : wish_(wish), clock_(clock) {}
  Comfort(const Comfort&) = delete;
  Comfort& operator=(const Comfort&) = delete;

  bool wanted() override;
  VkImageView apply(backend::Device& device, backend::Allocator& allocator, VkCommandBuffer cmd, VkImageView picture,
                    uint64_t number, present::Size size) override;
  void close(uint64_t point) override;
  void destroy() override;
  // Makes the pipelines as the first picture does: for a worker (backend/pool.h).
  static void rehearse(backend::Device& device);

  struct Stats {
    uint64_t pictures = 0, measured = 0, started_again = 0, sizes = 0, failures = 0;
  };
  const Stats& stats() const { return stats_; }

  // For the tests: more uses for the result's image, and the image of the last one.
  VkImageUsageFlags result_usage = 0;
  VkImage result_image() const { return sized_.result.image.handle; }

 private:
  // The push constants, as the shaders' block.
  struct Constants {
    float row[3][4];
    float limits[4];  // the allowance: absolute, relative, at most; the rise: absolute
    float more[4];    // the rise: relative; the seconds since the last measure; the limiter on; the reference valid
    float size[4];    // the picture's; the tiles'
  };
  struct Target {
    backend::Image image;
    VkImageView view = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
  };
  enum Step { kTiles, kState, kApply, kSteps };
  // What depends on the picture: its result, and the sets that read it.
  struct Sized {
    VkImageView picture = VK_NULL_HANDLE;
    uint64_t number = 0;  // the picture's
    present::Size size;
    Target result;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet tiles = VK_NULL_HANDLE, apply[2] = {};
    uint64_t point = 0;  // of a retired one: the last submit that used it, 0 for the open one
  };

  bool make_pipelines();
  bool load(VkCommandBuffer cmd);
  bool make_target(Step step, present::Size size, Target& target);
  void drop_target(Target& target);
  bool make_sized(VkImageView picture, uint64_t number, present::Size size);
  void drop_sized(Sized& sized);
  void retire();
  void write_set(VkDescriptorSet set, uint32_t binding, VkImageView view, VkSampler sampler);
  void draw(VkCommandBuffer cmd, Step step, const Target& target, present::Size size, VkDescriptorSet set);

  Wish (*wish_)();
  double (*clock_)();
  Wish now_;

  backend::Device* device_ = nullptr;
  backend::Allocator* allocator_ = nullptr;
  backend::Ahead ahead_;  // of the pipelines
  enum class Loaded : uint8_t { kNo, kYes, kFailed } loaded_ = Loaded::kNo;
  VkSampler point_sampler_ = VK_NULL_HANDLE, linear_sampler_ = VK_NULL_HANDLE;
  VkDescriptorSetLayout set_layout_ = VK_NULL_HANDLE;
  VkPipelineLayout layout_ = VK_NULL_HANDLE;
  VkRenderPass passes_[kSteps] = {};
  VkPipeline pipelines_[kSteps] = {};
  VkDescriptorPool pool_ = VK_NULL_HANDLE;
  Target measured_;    // each tile's brightness now
  Target history_[2];  // each tile's reference and gain, written in turn
  VkDescriptorSet state_sets_[2] = {};  // the measure with the history of that number
  uint32_t current_ = 0;                // the history written last
  bool have_history_ = false;
  double last_measure_ = 0.0;

  Sized sized_;
  std::vector<Sized> retired_;
  bool used_ = false;  // since the last close
  Stats stats_;
};

}  // namespace bf::render::features::hud
