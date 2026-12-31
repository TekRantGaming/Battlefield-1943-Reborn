// The mesh pass of Reborn's electric weapon skin on our layer (task T-0214, row 33 of docs/renderer-parity.md
// section 10), as NativeXRenderer's KeepSkinDraw and DrawSkinOver do it (Reborn 0.4.8.12, 11530c90: draw.cpp,
// UpscaleScene in renderer.cpp, kOverPSHead, kOverPS and WeaponSkinOverConstants in weapon_skin.cpp; MIT, Copyright (c)
// 2026 Gustavo Garcia), on our Vulkan backend.
//
// A draw of the first person weapon that took a skinned copy (WeaponSkin::view) is kept (KeepSkinDraw): its targets
// the output's size, its depth tested, one sample, with vertex constants; 64 at most a frame. At the keep the gun's
// frame is read from the draw's vertex float constants (c255.x the step between bones, the body's and the magazine's
// bone rows at 17 plus the step times the bone, c12 to c15 the weapon's view projection) into SkinStorm::gun_frame.
// Where the overlay runs (UpscaleScene, before WeaponSkinBloom), the mesh pass's target (SkinOverlay::over_target, the
// scene depth's size, RGBA16F) is cleared to 0 and each kept draw drawn again into it (DrawSkinOver) with the skin's
// pixel shader kOverPS: the draw's own vertex shader and state, its depth compared EQUAL to the scene depth and not
// written, the storm's light of the copy's plain view (WeaponSkinPlainView) where the gun is, alpha 1 there. A depth
// of another size than the target: the target only cleared. SkinOverlay::draw then reads the target.
//
// Our draw path draws a kept draw with a feature's own fragment module through HostDraws::draw_over (task T-0264):
// kOverPS takes its set there at set 3, the only change to NativeXRenderer's text (shaders.py, mesh_spirv.inc).
//
// Where ours differs, each the recommended path (docs/renderer-feature-extras.md):
//  - NativeXRenderer checks at the keep that the draw's pipeline is ready and does not keep a draw whose pipeline is
//    not. Ours keeps it and skips it at the draw (draw_over's kCompiling), so such a draw counts toward the 64.
//  - NativeXRenderer reads the clock for each kept draw's constants; ours once for the pass.
//  - Our targets have one sample, always: the gate's sample count is 1.
//
// Host C++20 with the Vulkan headers. Nothing of the game, ReXGlue, NativeXRenderer or DiligentCore. One thread at a
// time.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "../../backend/backend.h"
#include "../../draw/src/host_draw.h"
#include "../../draw/src/pipelines.h"
#include "../game/kept_draws.h"
#include "../motion/view_moves.h"
#include "skin.h"

namespace bf::render::features::extras {

constexpr uint32_t kMeshMostDraws = 64;  // KeepSkinDraw's limit a frame
constexpr VkFormat kMeshFormat = VK_FORMAT_R16G16B16A16_SFLOAT;  // WeaponSkinOverTarget's TEX_FORMAT_RGBA16_FLOAT

// KeepSkinDraw's gate (draw.cpp, the call after the weapon export): the draw took a skinned copy (skin_tex_now_), its
// size target has the output's size, its depth is tested, its targets have one sample, it reads vertex constants.
struct SkinMeshGate {
  bool skinned = false;
  bool output_sized = false;
  bool depth_test = false;
  uint32_t samples = 1;
  bool vertex_constants = false;
};
bool skin_mesh_takes(const SkinMeshGate& gate);

// KeepSkinDraw's look at the gun's bones: `c` is the draw's 256 vertex float constants (four floats each). The step
// is c255.x; the body's rows start at 17 plus the step times `body_bone` (rounded), the magazine's likewise. False,
// and nothing given, when the step is not above 0.5 and below 8.5 or either row's last vector would be c255 or past.
// Else `body`, `magazine` and `view_projection` (c12 to c15) point into `c`.
bool skin_mesh_rows(const float* c, int body_bone, int mag_bone, const float*& body, const float*& magazine,
                    const float*& view_projection);

// The mesh pass's constants for a kept draw (DrawSkinOver's k): the motion pass's ndc_to_pixels 0, then sk, sk2 and
// sk3 of SkinStorm::over_constants for the copy's size.
void skin_mesh_constants(float (&k)[16], const SkinStorm& storm, float width, float height, double clock,
                         double micros, float light, float held);

// The pass's target and depth (DrawSkinOver's target and depth). The target is an image of kMeshFormat, `width` x
// `height`, one level; its old texels are not kept (it is cleared). The depth is the scene depth target's view (its
// depth and stencil aspects) in DEPTH_STENCIL_ATTACHMENT_OPTIMAL, put there by the caller after the game's writes
// (Targets::use with TargetUse::kAttachment), or none.
struct SkinMeshTarget {
  VkImage image = VK_NULL_HANDLE;
  VkImageView view = VK_NULL_HANDLE;
  uint32_t width = 0, height = 0;
  VkImageView depth = VK_NULL_HANDLE;
  VkFormat depth_format = VK_FORMAT_UNDEFINED;
  uint32_t depth_width = 0, depth_height = 0;
};

class SkinMesh {
 public:
  SkinMesh() = default;
  SkinMesh(const SkinMesh&) = delete;
  SkinMesh& operator=(const SkinMesh&) = delete;
  ~SkinMesh() { destroy(nullptr, nullptr); }

  // The module, its sampler (linear, wrapped: KeepSkinDraw's skin_sampler_), its set layout (the constants at binding
  // 0, skinTex at binding 1) and its constants' buffer.
  bool create(backend::Device& device, backend::Allocator& allocator, std::string* error);
  // Frees everything; the GPU must be done with every pass. With `draws` and `pipelines` (either may be null) their
  // framebuffers and pipelines of this pass go first (HostDraws::drop_over, Pipelines::drop_over).
  void destroy(draw::HostDraws* draws, draw::Pipelines* pipelines);

  // KeepSkinDraw, for a draw that passed skin_mesh_takes, recorded with `call`. `plain` is the copy's plain view
  // (WeaponSkin::plain_view) of `width` x `height`. With the frame's list not full and a plain view, the gun's frame is
  // told to `storm` (skin_mesh_rows, then SkinStorm::gun_frame with the weapon's projection scales `px` and `py`, the
  // Iron Sight's move `view_move` or null, and the clocks), and the draw is kept: its call and native state copied.
  // `moved`: how the draw was moved in the view, null when it was not. It is drawn again at the same place.
  // (NativeXRenderer draws it again where the game has it, so its light goes out while the Iron Sight moves the gun.)
  enum class Keep { kKept, kFull, kNoPlain, kNotMade };
  Keep keep(const draw::DrawCall& call, VkImageView plain, uint32_t width, uint32_t height, SkinStorm& storm,
            float px, float py, const double* view_move, double clock, double micros,
            const motion::MovedDraw* moved = nullptr);
  size_t kept() const { return kept_.size(); }

  // DrawSkinOver, into `cmd` (outside any render pass but the one `draws` left open, which it ends): the target
  // cleared to 0, then with a depth of the target's size each kept draw drawn again (KeptDraws::draw_over) with its
  // constants (skin_mesh_constants; `light` NXR_SKIN_LIGHT, `held` NXR_SKIN_STRIKE_AGE). Leaves the target in
  // SHADER_READ_ONLY_OPTIMAL for the fragment shader (SkinOverlay::draw) and no render pass open. The frame's kept
  // draws go either way. Returns how many were drawn (kDrawn or kUploads).
  uint32_t draw(VkCommandBuffer cmd, draw::HostDraws& draws, uint64_t frame, const SkinMeshTarget& target,
                const SkinStorm& storm, double clock, double micros, float light = 1.0f, float held = -1.0f);
  // The frame's kept draws go without a pass (no overlay this frame).
  void clear() { kept_.clear(); }

  // Once a frame after its submit: what was let go is freed when the GPU is past it, and the framebuffers draw_over
  // made with a target or depth view no longer drawn into go then too (HostDraws::drop_over). Call it before
  // SkinOverlay::end_frame, which frees the old target's view on the same rule.
  void end_frame(draw::HostDraws& draws);

  VkShaderModule fragment() const { return fragment_; }
  VkDescriptorSetLayout set_layout() const { return set_layout_; }

  struct Stats {
    uint64_t kept = 0, full = 0, no_plain = 0, frames_told = 0;  // keep's results; gun frames told
    uint64_t passes = 0, untested = 0, drawn = 0, compiling = 0, failed = 0;  // draw: passes, only cleared, results
    uint64_t results[uint32_t(draw::DrawResult::kCount)] = {};
  };
  const Stats& stats() const { return stats_; }

 private:
  struct Kept {
    KeptDraw draw;
    VkImageView plain = VK_NULL_HANDLE;
    float width = 0.0f, height = 0.0f;
    motion::MovedDraw moved;
  };
  struct Retired {
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;  // a target or depth view whose framebuffers go (not destroyed here)
    uint32_t frames = 0;
    uint64_t point = 0;
  };

  VkDescriptorSet descriptor_set();
  void note_view(VkImageView& last, VkImageView now);

  backend::Device* device_ = nullptr;
  backend::Allocator* allocator_ = nullptr;
  VkShaderModule fragment_ = VK_NULL_HANDLE;
  VkSampler sampler_ = VK_NULL_HANDLE;
  VkDescriptorSetLayout set_layout_ = VK_NULL_HANDLE;
  backend::Buffer constants_;  // kMeshMostDraws slots of kSlot bytes
  VkDeviceSize slot_ = 256;
  VkDescriptorPool pool_ = VK_NULL_HANDLE;
  std::vector<std::unique_ptr<Kept>> kept_;  // stable addresses: KeptDraw::call points into its own object
  std::vector<Retired> retired_;
  VkImageView last_target_ = VK_NULL_HANDLE, last_depth_ = VK_NULL_HANDLE;
  Stats stats_;
};

}  // namespace bf::render::features::extras
