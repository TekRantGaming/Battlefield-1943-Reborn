// The draw path's targets as textures of the weather's GPU layer (../gfx/gfx.h), and the world's depth.
#pragma once

#include <cstdint>

#include "../../../draw/src/resolved_textures.h"
#include "../../../draw/src/session.h"
#include "../../game/frame.h"
#include "../gfx/gfx.h"

namespace bf::render::weather {

// A target of the draw path, taken for a pass of the weather and handed back: the layout its last use left goes over and
// comes back, so that both sides' barriers follow on.
class TargetTexture {
 public:
  // The texture of the target's image, null when it cannot be made. The caller has called HostSession::target_read or
  // target_write before (a multisampled twin). `twin`: of that twin instead, which the caller has brought up to date
  // (Targets::msaa_draw_view).
  gfx::ITexture* take(gfx::IRenderDevice& device, draw::Target& target, const char* name, bool twin = false);
  // The other image of the target that was taken (draw::Targets::other_image), for a pass that draws the whole picture
  // anew into it and reads the first one. Null: the target has none. After such a pass `moved`: the picture is in it
  // now.
  gfx::ITexture* take_other(gfx::IRenderDevice& device, const char* name);
  void moved(draw::Targets& targets);
  // After the pass, with the context's `end` called.
  void give_back();
  void release();
  gfx::ITexture* texture() const { return kept_[0].texture; }

 private:
  // The last two that were taken, the newest first: a target may change between two images (draw::Targets::pass_beside).
  struct Kept {
    gfx::RefCntAutoPtr<gfx::ITexture> texture;
    uint64_t image = 0;  // backend::Image::serial
    VkImageView attachment = VK_NULL_HANDLE, sampled = VK_NULL_HANDLE;
  };
  Kept kept_[2];
  draw::Target* target_ = nullptr;
  bool twin_ = false, other_ = false;  // other_: kept_[1] is the target's other image
};

// A texture the game resolved to, taken for a pass that samples it and handed back, as TargetTexture.
class ResolvedView {
 public:
  // `view`: the view of it a draw sampled; `packed`: of its packed copy. When it shows another picture since
  // (draw/src/given.h), what it shows now is taken.
  gfx::ITexture* take(gfx::IRenderDevice& device, draw::ResolvedTexture& texture, VkImageView view, bool packed,
                      const char* name);
  void give_back();
  void release();

 private:
  // The last two that were taken, the newest first: the pictures of a texture take turns from frame to frame.
  struct Kept {
    gfx::RefCntAutoPtr<gfx::ITexture> texture;
    uint64_t image = 0;  // backend::Image::serial
    VkImageView view = VK_NULL_HANDLE;
  };
  Kept kept_[2];
  draw::ResolvedTexture::Use* use_ = nullptr;
};

// A texture of the game's that only a view is known of (features::VertexTextureView): it stays in the shaders' layout.
class GameTexture {
 public:
  gfx::ITextureView* take(gfx::IRenderDevice& device, const features::VertexTextureView& view, uint32_t size,
                          const char* name);
  void release();

 private:
  gfx::RefCntAutoPtr<gfx::ITexture> texture_;
  uint64_t view_ = 0, image_ = 0;
  uint32_t format_ = 0, size_ = 0;
};

// The world's depth from the end of the opaque draws, before the first person weapon's draws clear it
// (NativeXRenderer's g_night_world): an R32_FLOAT copy of the scene's depth, made once a frame.
class WorldDepth {
 public:
  bool make(gfx::IRenderDevice& device, gfx::IDeviceContext& context, gfx::ITexture* depth, uint64_t frame);
  void release();
  // This frame's, else null.
  gfx::ITexture* of(uint64_t frame) const { return made_ && frame_ == frame ? texture_.RawPtr() : nullptr; }

 private:
  gfx::RefCntAutoPtr<gfx::ITexture> texture_;
  gfx::RefCntAutoPtr<gfx::IPipelineState> pipeline_;
  gfx::RefCntAutoPtr<gfx::IShaderResourceBinding> binding_;
  bool tried_ = false, made_ = false;
  uint64_t frame_ = 0;
};

}  // namespace bf::render::weather
