// The overlay of Reborn's electric weapon skin on our layer (task T-0214, row 33 of docs/renderer-parity.md
// section 10), as NativeXRenderer's WeaponSkinBloom and MakeFx do it (Reborn 0.4.8.12, 11530c90: weapon_skin.cpp;
// NativeXRenderer is MIT, Copyright (c) 2026 Gustavo Garcia), on our Vulkan backend.
//
// Over the picture, before the HUD, while the skin is worn: the storm's light as the mesh pass drew it (its target, a
// texture of the depth's size, RGBA16F, its alpha the gun) a quarter the view's size with its mips (kBloomExtractPS);
// where the gun is (kAnchorPS, a texture of 8 texels, eased); with the gun drawn lately, the smoke particles moved on a
// compute pass (kFxCS) and drawn (kParticleVS, kParticlePS), and the bolts (kBoltVS, kBoltPS, off by default); then the
// storm's light and its bloom laid over the gun's part of the picture (kAreaVS, kBloomApplyPS).
//
// The shaders are NativeXRenderer's text, compiled by shaders.py into overlay_spirv.inc. Each pass is drawn as
// DiligentCore draws it: a viewport flipped in y (D19), the pipelines' samplers (point or linear, clamped), the blends
// of BloomPipeline (the target's alpha never written), the quarter's mips made by linear blits.
//
// The mesh pass itself (kOverPS on the gun's kept draws) is not here: our draw path cannot draw a kept draw with a
// feature's own pixel shader yet (swarm/proposed/T-0214-4.md). draw() takes its target as an input; over_target() makes
// one as WeaponSkinOverTarget does.
//
// Host C++20 with the Vulkan headers. Nothing of the game, ReXGlue, NativeXRenderer or DiligentCore. One thread at a
// time.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "../../backend/backend.h"
#include "skin.h"

namespace bf::render::features::extras {

// The particles: 512 of smoke, then 96 sparks; 6 bolts (five in the storm, the sixth the strike) of 16 pieces each.
constexpr uint32_t kOverlaySmoke = 512, kOverlaySparks = 96, kOverlayParticles = kOverlaySmoke + kOverlaySparks;
constexpr uint32_t kOverlayBolts = 6, kOverlayBoltPieces = 16;
constexpr uint32_t kOverlayParticleBytes = 48;  // kBloomCommon's Particle: three vec4
constexpr uint32_t kOverlayConstants = 60;      // kBloomCommon's BloomConstants: fifteen vec4 (240 bytes)

// AimNow: how far the aim is in, from how far the player aims down the sights (AdsBlendNow of dof.cpp, 0 to 1).
float overlay_aim(float ads);

// The developer's checks WeaponSkinBloom reads once from the environment, with their defaults. The game feature reads
// them (NXR_SKIN_BLOOM_SHOW and the rest, by the same names); the test sets them.
struct OverlaySettings {
  float show = 0.0f;         // NXR_SKIN_BLOOM_SHOW: 1 the overlay alone
  float strength = 0.5f;     // NXR_SKIN_BLOOM: the bloom's strength
  float glow = 1.0f;         // NXR_SKIN_GLOW: the storm's light's strength over the picture
  float fx = 1.0f;           // NXR_SKIN_FX: 0 no particles
  float mag_along = 0.03f;   // NXR_SKIN_MAG_ALONG: the magazine's place along the gun from its middle (m)
  float mag_length = 0.13f;  // NXR_SKIN_MAG_LENGTH: its length (m)
  float smoke_from = -0.35f, smoke_to = 1.02f;  // NXR_SKIN_SMOKE_FROM, _TO: the smoke's stretch, in half lengths
  float bolts = 0.0f;        // NXR_SKIN_BOLTS: 1 the bolts, the strike and the sparks drawn
  float held = -1.0f;        // NXR_SKIN_STRIKE_AGE (Strikes): every bolt held at that age; below 0 off
};

// What the caller gives each frame (WeaponSkinBloomInputs).
struct OverlayInputs {
  uint32_t width = 0, height = 0;              // the view's part of the colour, in its pixels
  uint32_t depth_width = 0, depth_height = 0;  // and of the depth
  float ads = 0.0f;          // how far the player aims down the sights (0 to 1)
  float dark = 0.0f;         // how dark it is (0 day, 1 night)
  bool after_night = false;  // drawn over the picture after the night pass
  float px = 0.0f, py = 0.0f;  // the weapon's view's projection (clip x = px * view x, clip w = view z); 0 not known
};

// The step's seconds as WeaponSkinBloom takes them: a sixtieth the first time (`last` below 0), else the time since the
// last, from a millisecond to a twentieth.
float overlay_step(double last, double now);

// WeaponSkinBloom's constants (BloomConstants, 60 floats) for the clock `clock` (seconds, the skin's clock), the steady
// clock `micros`, the step `dt` and the frame's number `frame` (counted from 1). The storm gives the strikes' held age
// none: `settings.held` does. Returns the points' result (GunPoints); the gun's five vectors are left in k[36..55] as
// GunPoints wrote them even when it says no (the muzzle behind the eye), as NativeXRenderer leaves them.
bool overlay_constants(float (&k)[kOverlayConstants], const OverlayInputs& in, const SkinStorm& storm, double clock,
                       double micros, float dt, uint32_t frame, const OverlaySettings& settings);

class SkinOverlay {
 public:
  SkinOverlay() = default;
  SkinOverlay(const SkinOverlay&) = delete;
  SkinOverlay& operator=(const SkinOverlay&) = delete;
  ~SkinOverlay() { destroy(); }

  // The device must have dynamic rendering. Pipelines are made at their first use.
  bool create(backend::Device& device, backend::Allocator& allocator, std::string* error);
  // Asks for every pipeline that draws over a picture of this format, for the workers to make before (backend/pool.h).
  static void rehearse(backend::Device& device, backend::Allocator& allocator, VkFormat format);
  // Frees everything. The GPU must be done with every pass.
  void destroy();
  void set_settings(const OverlaySettings& settings) { settings_ = settings; }
  const OverlaySettings& settings() const { return settings_; }

  // WeaponSkinOverTarget: the mesh pass's target, RGBA16F, `width` x `height` (the scene depth's), made anew when that
  // changes (the old one freed when the GPU is past it). Its layout is the caller's: the mesh pass draws into it and
  // leaves it in SHADER_READ_ONLY_OPTIMAL for draw(). VK_NULL_HANDLE when it could not be made.
  VkImageView over_target(uint32_t width, uint32_t height);
  VkImage over_image() const { return over_.handle; }

  // WeaponSkinBloom. `color` is the picture (`format`), in COLOR_ATTACHMENT_OPTIMAL; `depth` the scene depth's view (its
  // depth aspect) and `over` the mesh pass's target, both in SHADER_READ_ONLY_OPTIMAL and done with by earlier writes.
  // The clocks as for overlay_constants. Records outside any render pass. False when the view is under 64 x 64, an input
  // is missing or a pipeline could not be made: nothing of the passes was recorded then.
  bool draw(VkCommandBuffer cmd, VkImageView color, VkFormat format, VkImageView depth, VkImageView over,
            const OverlayInputs& in, const SkinStorm& storm, double clock, double micros);
  // The same with the constants given and whether the particles run (`fx`, still only when their pipelines exist): the
  // passes alone, for the test.
  bool draw_with(VkCommandBuffer cmd, VkImageView color, VkFormat format, VkImageView depth, VkImageView over,
                 const float (&k)[kOverlayConstants], bool fx);

  // Once a frame after its submit: what was let go is freed when the GPU is past it.
  void end_frame();

  struct Stats {
    uint64_t draws = 0, fx_draws = 0, failed = 0;
  };
  const Stats& stats() const { return stats_; }
  const float* constants() const { return k_; }  // the last draw()'s
  bool fx_ready() const { return fx_ready_; }
  // For the test's read back: the anchor (8 x 1, RGBA16F, SHADER_READ_ONLY_OPTIMAL between draws), the quarter (4
  // levels, the same) and the particles (608 of 48 bytes).
  VkImage anchor_image() const { return anchor_.handle; }
  VkImage quarter_image() const { return quarter_.handle; }
  uint32_t quarter_width() const { return quarter_w_; }
  uint32_t quarter_height() const { return quarter_h_; }
  VkBuffer particles_buffer() const { return particles_.handle; }

 private:
  enum Kind { kExtract, kAnchor, kApply, kParticles, kBolts, kKinds };
  struct Pipeline {
    VkFormat format = VK_FORMAT_UNDEFINED;
    Kind kind = kExtract;
    VkPipeline pipeline = VK_NULL_HANDLE;
  };
  struct Retired {
    backend::Image image;
    VkImageView views[2] = {};
    VkDescriptorPool pool = VK_NULL_HANDLE;
    uint32_t frames = 0;
    uint64_t point = 0;
  };

  const Pipeline* pipeline(VkFormat format, Kind kind);
  bool make_fx();
  VkDescriptorSet descriptor_set(VkDescriptorSetLayout layout);
  bool make_quarter(uint32_t qw, uint32_t qh);
  bool make_anchor(VkCommandBuffer cmd);
  void retire(backend::Image& image, VkImageView& a, VkImageView& b);

  backend::Device* device_ = nullptr;
  backend::Allocator* allocator_ = nullptr;
  OverlaySettings settings_;
  VkSampler point_ = VK_NULL_HANDLE, linear_ = VK_NULL_HANDLE;
  VkShaderModule vs_ = VK_NULL_HANDLE, extract_ps_ = VK_NULL_HANDLE, anchor_ps_ = VK_NULL_HANDLE,
                 area_vs_ = VK_NULL_HANDLE, apply_ps_ = VK_NULL_HANDLE, fx_cs_ = VK_NULL_HANDLE,
                 particle_vs_ = VK_NULL_HANDLE, particle_ps_ = VK_NULL_HANDLE, bolt_vs_ = VK_NULL_HANDLE,
                 bolt_ps_ = VK_NULL_HANDLE;
  VkDescriptorSetLayout sets_[kKinds] = {}, fx_set_ = VK_NULL_HANDLE;
  VkPipelineLayout layouts_[kKinds] = {}, fx_layout_ = VK_NULL_HANDLE;
  VkPipeline fx_pipeline_ = VK_NULL_HANDLE;
  bool fx_tried_ = false, fx_ready_ = false;
  std::vector<Pipeline*> pipelines_;
  backend::Buffer constants_, particles_;
  bool particles_cleared_ = false;
  VkDescriptorPool pool_ = VK_NULL_HANDLE;
  std::vector<Retired> retired_;
  backend::Image quarter_, anchor_, over_;
  VkImageView quarter_view_ = VK_NULL_HANDLE, quarter_level0_ = VK_NULL_HANDLE, anchor_view_ = VK_NULL_HANDLE,
              over_view_ = VK_NULL_HANDLE, unused_view_ = VK_NULL_HANDLE;
  uint32_t quarter_w_ = 0, quarter_h_ = 0, over_w_ = 0, over_h_ = 0;
  double last_ = -1.0;
  uint32_t frame_ = 0;
  float k_[kOverlayConstants] = {};
  Stats stats_;
};

}  // namespace bf::render::features::extras
