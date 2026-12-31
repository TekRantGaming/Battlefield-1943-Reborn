// Where the sea and the window glass are in the view, for their own reflections (native_x_renderer_reflection_mode,
// native_x_renderer_glass_reflections): their draws drawn again, each pixel its depth and 0 where there is none. And the
// picture as it was right after the sea: no reflection goes over what was drawn on the water since.
//
// The rules are NativeXRenderer 0.4.8.12's (D190, D191: KeepGlassDraw, DrawGlassMask, TakeSeaAfter in its draw.cpp,
// MakeSeaMask and ApplyLensPass in renderer.cpp; MIT, Copyright (c) 2026 Gustavo Garcia: LICENSE-NativeXRenderer).
//
// Host C++20 with the Vulkan headers. One thread at a time, the one that draws.
#pragma once

#include <cstdint>
#include <vector>

#include "../../../draw/src/host_draw.h"
#include "../../game/frame.h"
#include "../gfx/gfx.h"
#include "replays.h"

namespace bf::render::weather {

class ReflectMasks {
 public:
  // For the next frame.
  void set(bool sea, bool glass) { sea_.on = sea, glass_.on = glass; }
  bool on() const { return sea_.on || glass_.on; }
  bool sea_on() const { return sea_.on; }
  bool panes() const { return !glass_.kept.empty(); }  // window glass was drawn this frame
  // A draw our layer drew.
  void drawn(draw::HostDraws& draws, const features::DrawInfo& info, uint32_t classes);

  // The masks of this frame, of the size of `target`; null when nothing was drawn into one. The kept draws go. The sea
  // is where its depth is what the scene's depth (`depth`, `target`) holds, or a hair nearer. The panes are drawn
  // without a depth test, the nearest of them stays. `context` records, and is closed while the draw path draws into
  // the same command buffer.
  gfx::ITextureView* sea(gfx::IRenderDevice& device, gfx::IDeviceContext& context, draw::HostDraws& draws,
                         gfx::ITexture* depth, const draw::Target& target);
  gfx::ITextureView* glass(gfx::IRenderDevice& device, gfx::IDeviceContext& context, draw::HostDraws& draws,
                           uint32_t width, uint32_t height);
  // Whether the sea's last mask knows how much of the sea shows through what was drawn over it since (smoke, dust, spray, a
  // flag): its second channel, 1 all and 0 nothing, also where the sea is not. False too when a draw could not be told of yet.
  bool covered() const { return covered_; }
  // The scene's colour after the sea's last draw of `frame`, and that picture; null when there is none of the frame.
  void take_after_sea(gfx::IRenderDevice& device, gfx::IDeviceContext& context, gfx::ITexture* color, uint64_t frame);
  gfx::ITexture* after_sea(uint64_t frame) const { return after_ && after_frame_ == frame ? after_.RawPtr() : nullptr; }

  // The frame's end.
  // The late sky was drawn, and nothing else over the sea yet: its picture is due once more.
  bool only_sky_since(uint64_t frame) const { return sea_.on && sea_done_ && over_whole_ && over_sea_.empty() && after_sea(frame); }
  void present() { sea_.kept.clear(), glass_.kept.clear(), over_sea_.clear(), sea_done_ = false; }
  // The GPU must be done with it. `draws`: the session's, which let their pipelines and framebuffers go.
  void release(draw::HostDraws* draws);

  struct Counts {
    uint64_t masks = 0, drawn = 0, waiting = 0, after = 0;
  };
  const Counts& sea_counts() const { return sea_.counts; }
  const Counts& glass_counts() const { return glass_.counts; }

 private:
  struct Mask {
    bool on = false;
    std::vector<draw::RecordedDraw> kept;
    ReplayTarget target;
    Counts counts;
  };
  gfx::ITextureView* draw(Mask& mask, const char* name, gfx::IRenderDevice& device, gfx::IDeviceContext& context,
                          draw::HostDraws& draws, uint32_t width, uint32_t height, gfx::ITexture* depth,
                          const draw::Target* target);

  // Draws the kept draws over the sea into the mask's second channel.
  bool draw_cover(VkCommandBuffer cmd, draw::HostDraws& draws, draw::DrawOver over);

  Mask sea_, glass_;
  std::vector<draw::RecordedDraw> over_sea_;
  bool sea_done_ = false, over_whole_ = true, covered_ = false;
  ReplayProgram program_;
  gfx::RefCntAutoPtr<gfx::ITexture> after_;
  uint64_t after_frame_ = ~0ull;
};

}  // namespace bf::render::weather
