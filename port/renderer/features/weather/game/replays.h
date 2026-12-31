// What the passes share that draw some of the view's draws again (scene_masks.h, reflect_masks.h, road_map.h) on our
// draw path (HostDraws::replay): a fragment program of ours, the target it draws into, and another camera.
//
// One thread at a time, the one that draws.
#pragma once

#include <cstdint>

#include "../../../draw/src/host_draw.h"
#include "../gfx/gfx.h"

namespace bf::render::weather {

inline bool was_drawn(draw::DrawResult result) {
  return result == draw::DrawResult::kDrawn || result == draw::DrawResult::kUploads;
}

// A program of shaders.py that reads nothing but push constants.
class ReplayProgram {
 public:
  // False when it cannot be made. Asked again it answers the same.
  bool make(gfx::IRenderDevice& device, const char* name);
  void into(draw::DrawOver& over) const { over.fragment = fragment_, over.set_layout = set_layout_, over.set = set_; }
  // The GPU must be done with it. `draws`: the session's, whose pipelines of this program go too.
  void release(draw::HostDraws* draws);

 private:
  int state_ = 0;  // 1 made, -1 cannot be
  const backend::Device* device_ = nullptr;
  VkShaderModule fragment_ = VK_NULL_HANDLE;
  // HostDraws binds a set of the feature's: this one is empty.
  VkDescriptorSetLayout set_layout_ = VK_NULL_HANDLE;
  VkDescriptorPool pool_ = VK_NULL_HANDLE;
  VkDescriptorSet set_ = VK_NULL_HANDLE;
};

// A mask of the view's size, drawn with the scene's depth beside it or alone.
class ReplayTarget {
 public:
  // The mask cleared to 0 (its second channel, if it has one, to 1), made new when `desc` or the depth target changed, and where the draw path's render passes
  // take the two. `context` is closed then: after the replays, end(). Null when it cannot be made. `target` is the
  // scene's depth and `depth` the same as this layer has it, both null for a mask without one.
  gfx::ITextureView* begin(gfx::IRenderDevice& device, gfx::IDeviceContext& context, draw::HostDraws& draws,
                           const gfx::TextureDesc& desc, gfx::ITexture* depth, const draw::Target* target,
                           draw::DrawOver& over);
  void end(gfx::IDeviceContext& context, draw::HostDraws& draws);
  gfx::ITextureView* read() const { return texture_->GetDefaultView(gfx::TEXTURE_VIEW_SHADER_RESOURCE); }
  void release(draw::HostDraws* draws);

 private:
  gfx::RefCntAutoPtr<gfx::ITexture> texture_;
  // The depth target the framebuffers were made with: its view, and its image's number (a new view can have the handle
  // of one that is gone).
  VkImageView depth_view_ = VK_NULL_HANDLE;
  uint64_t depth_image_ = 0;
  VkCommandBuffer commands_ = VK_NULL_HANDLE;  // between begin and end
};

// The two targets where the draw path's render passes take them, with this layer's recording closed for it. `depth` may
// be null.
void hand_over(gfx::IDeviceContext& context, gfx::ITexture* color, gfx::ITexture* depth);

// What a replay into a map of the world changes of a draw's constants: its camera's four registers, and the NDC
// transform, which the map has none of. DrawOver::constants, with a MapEdit as its context.
struct MapEdit {
  uint32_t reg = 0;
  float rows[4][4] = {};
};
void edit_for_map(void* map_edit, draw::DrawConstants& constants);

}  // namespace bf::render::weather
