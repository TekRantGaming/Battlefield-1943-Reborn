// SPDX-License-Identifier: MIT OR Apache-2.0
// From NativeXRenderer christmas_recolour.cpp, christmas_look.cpp and draw.cpp (D420, D422, D667, D670, D671; MIT,
// LICENSE-NativeXRenderer beside this file), on our own draw and load hooks.
//
// While the event is on, some of the game's textures are drawn as recoloured copies: the bazooka as a candy cane, the
// infantry's rifles striped on their wood, the grenades red and green, the uniforms as Santa's red and the elves' green,
// the beach houses as gingerbread, the Scout's charge as a present.
#pragma once

#include <cstdint>
#include <vector>

#include "../../draw/src/host_draw.h"
#include "../weather/game/texture_copy.h"
#include "common.h"
#include "palms.h"
#include "sleigh.h"
#include "hats.h"

namespace bf::render::event {

class Recolour final : public draw::DrawHook, public draw::TextureLoadHook {
 public:
  // At a frame's end: the rooms' buildings (their walls are the gingerbread houses'), and old copies let go.
  void present(const std::vector<NightRoom>& rooms, uint32_t rooms_version);
  bool due() const;
  // For each room, the frame the game last drew its building's roof (0: never), and the frame now: the sweets stand
  // only on roofs that are drawn, so not on a ruin.
  std::vector<uint64_t> roofs_seen(const std::vector<NightRoom>& rooms) const;
  uint64_t frame() const { return frame_; }
  // The palm the last draw told to the hooks is of, by its bark (palms.h).
  Palms::Part palm() const { return palm_; }
  // The air raid's sleigh, told its bombers' draws and given what to leave out (sleigh.h).
  Sleigh& sleigh() { return sleigh_; }
  // What `make` will ask for, before the first time.
  void ahead(gfx::IRenderDevice& device, Recipes& recipes);
  // Outside a render pass: at most two copies.
  void make(gfx::IRenderDevice& device, gfx::IDeviceContext& context);
  void release();

  void load(draw::GuestTextureLoad& load) override;
  uint32_t calls() const override;
  void choose(const draw::DrawHookInfo& draw, draw::DrawChoice&) override;
  bool changes_constants(const draw::DrawHookInfo& draw, uint32_t stage, uint64_t) override;
  void constants(const draw::DrawHookInfo& draw, draw::DrawConstants& constants) override;
  bool edits(const draw::DrawHookInfo& draw) override;
  void before(const draw::DrawHookInfo& draw, draw::DrawEdit& edit) override;

  struct Counts {
    uint64_t textures = 0, copies = 0, given = 0, at_huts = 0;
    // Frames that drew a texture in the game's own colours, since its copy was not made yet: in all, and the most in a
    // row for one of them.
    uint64_t plain = 0;
    uint32_t plain_most = 0;
  };
  const Counts& counts() const { return counts_; }

 private:
  struct Known {
    resources::TextureKey key{};
    const draw::HostTexture* texture = nullptr;
    uint8_t kind = 0;
    uint32_t loads = 0;  // how often the game loaded it
    uint64_t asked = 0;
    // One copy, two for the houses' shared grey (the frames' icing and the roof).
    struct Copy {
      weather::TextureCopy texture;
      uint8_t kind = 0;
      uint32_t made_from = 0;  // the load it was made from
      bool wanted = false;
      uint64_t plain_at = 0;  // the last frame that drew without it
      uint32_t plain = 0;     // and how many did in a row
    } copies[2];
  };
  Known* find(const uint32_t (&fetch)[6]);
  bool far_house(const draw::DrawHookInfo& draw) const;
  // Whether a pixel stage of the draw now has a known texture: looked for once, in choose, and again when the stage or
  // the known ones changed since (the draw's own load of its textures lies between the calls).
  bool knows(const draw::ShaderInfo& stage, const uint32_t (*fetch)[6], bool anew = false);
  void known_changed();
  void describe(gfx::IRenderDevice& device, bool srgb, const Described& use);
  bool prepare(gfx::IRenderDevice& device);
  bool paint(gfx::IRenderDevice& device, gfx::IDeviceContext& context, Known& known, Known::Copy& copy);

  std::vector<Known> known_;
  uint64_t pages_[32] = {};  // a bit for the pages of the known ones, 2048 bits for all pages: a plain no for the rest
  uint32_t known_version_ = 0;
  struct {
    const draw::ShaderInfo* stage = nullptr;
    uint32_t version = 0;
    bool any = false;
  } draw_;
  std::vector<float> houses_;  // x y z of each building with rooms
  std::vector<uint64_t> seen_;  // each building's frame of its last roof draw
  std::vector<uint32_t> far_;  // each building's index count far off, where all of it is one mesh (NightRoom::intact[1])
  size_t house_ = 0;            // the building of the draw now, when at_hut_
  uint32_t houses_version_ = ~0u;
  uint64_t frame_ = 1;
  bool at_hut_ = false;
  // The raid: what this draw is of by its textures, whether it is left out, and for the bombers' camera its view
  // and projection (c12 to c15) and its object's place.
  Sleigh sleigh_;
  uint8_t raid_draw_ = 0, head_draw_ = 0;  // head_draw_: a soldier's head or kit (hats.h)
  void head(const draw::DrawHookInfo& draw, const float* constants);
  bool hide_ = false;
  float view_projection_[16] = {}, place_[3] = {};
  Palms::Part palm_ = Palms::kNone;
  int state_ = 0;  // 1 made, -1 cannot be
  gfx::RefCntAutoPtr<gfx::IShader> vs_, ps_;
  gfx::RefCntAutoPtr<gfx::IPipelineState> pipelines_[2];  // into RGBA8, into RGBA8 sRGB
  gfx::RefCntAutoPtr<gfx::IShaderResourceBinding> bindings_[2];
  gfx::RefCntAutoPtr<gfx::IBuffer> constants_;
  Counts counts_;
  uint32_t told_ = 0;  // lines in the log
};

}  // namespace bf::render::event
