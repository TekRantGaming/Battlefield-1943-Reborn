// A picture the game's draws sample and the copy of it that they sample in its place: the grass white with snow, a gun
// wet with rain.
#pragma once

#include <cstdint>

#include "../../../draw/src/host_textures.h"
#include "../gfx/gfx.h"

namespace bf::render::weather {

// What a draw samples: the game's own texture, or the picture a feature draws in its place. One layer with all its
// levels, in SHADER_READ_ONLY_OPTIMAL between the passes.
struct Picture {
  VkImage image = VK_NULL_HANDLE;
  VkImageView view = VK_NULL_HANDLE;
  VkFormat format = VK_FORMAT_UNDEFINED;
  uint32_t width = 0, height = 0, levels = 1;
  uint64_t number = 0;  // a feature's: another one when the view's handle comes back for another image
  bool skin = false;    // the weapon skin's, whose lightning is brighter than white

  bool same(const Picture& other) const {
    return image == other.image && view == other.view && number == other.number;
  }
  // The game's own; empty when the texture is not one picture.
  static Picture of(const draw::HostTexture& texture);
};
// The picture behind a view a feature draws. False: none it knows, or it is gone.
using PictureOf = bool (*)(VkImageView view, Picture& out);

// The picture of a draw's binding: `view` is what the draw samples of `texture`. False when it is not known.
bool picture_drawn(const draw::HostTexture& texture, VkImageView view, PictureOf others, Picture& out);

class TextureCopy {
 public:
  // The picture for a pass that reads it, null when it is none. The draw path keeps a texture while draws bind it, so it
  // must have been bound this frame or the last.
  gfx::ITextureView* source(gfx::IRenderDevice& device, const Picture& picture);
  gfx::ITextureView* source(gfx::IRenderDevice& device, const draw::HostTexture& texture) {
    return source(device, Picture::of(texture));
  }
  // The copy with all its levels, made anew at another size or format; a pass draws the first level.
  gfx::ITexture* target(gfx::IRenderDevice& device, uint32_t width, uint32_t height, gfx::TEXTURE_FORMAT format,
                        const char* name);
  // After the pass and the other levels: ready for the draws' shaders.
  void finish(gfx::IDeviceContext& context);
  // As the draws sample it, an array of one layer. Null before the first `finish`.
  VkImageView view() const;
  gfx::ITexture* made() const { return ready_ ? copy_.RawPtr() : nullptr; }
  // The image is another one from now on, though its handle may be the same.
  void forget(VkImage image);
  void release();

 private:
  gfx::RefCntAutoPtr<gfx::ITexture> from_, copy_;
  gfx::RefCntAutoPtr<gfx::ITextureView> picture_;
  Picture of_;
  bool ready_ = false;
};

}  // namespace bf::render::weather
