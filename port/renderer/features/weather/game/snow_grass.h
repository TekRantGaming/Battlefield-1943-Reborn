// The game's grass white while it snows, in the event or in any weather, when the fog's pass does not speckle it instead
// (Switches::speckle, on by itself since 0.4.8.14). The textures of the grass are known by their content when they load,
// and draws sample copies of them whose colour goes to a slightly blue white as the snow comes and back as it goes. The
// undergrowth's shaders lay a tint over the grass from the island's colours: that goes to the same white, in their draws
// of these textures.
//
// The rules, the list and the pass are NativeXRenderer 0.4.8.14's (D428, D447, D449, D533, D536, D542, D604, D669 in its
// christmas_look.h, christmas_recolour.cpp and draw.cpp; MIT, Copyright (c) 2026 Gustavo Garcia:
// LICENSE-NativeXRenderer).
//
// One thread at a time, the one that draws.
#pragma once

#include <chrono>
#include <cstdint>
#include <vector>

#include "../../../draw/src/host_draw.h"
#include "../gfx/gfx.h"
#include "../white_grass.h"
#include "texture_copy.h"

namespace bf::render::draw {
class HostSession;
}

namespace bf::render::weather {

class SnowGrass final : public draw::DrawHook, public draw::TextureLoadHook {
 public:
  struct Switches {
    // The ferns and the scrub keep their colour, and the fog's pass dusts them (native_x_renderer_snow_foliage).
    bool foliage_dust = true;
    bool undergrowth_white = true;  // but the undergrowth's own picture goes white as the grass
    bool ground_white = false;      // the terrain's own layers of grass too
    bool tint = true;
    bool speckle = true;  // the plants keep their own colour: the fog's pass lays the snow on them in speckles
  };

  // `pictures`: what is behind a view that a feature draws in place of a game's texture.
  SnowGrass(draw::HostSession& session, PictureOf pictures) : session_(session), pictures_(pictures) {}

  // Once a frame, at its end. `snowing`: how much it snows on the map, 0 to 1, as far as anyone knows now. The white
  // follows it, in or out over four seconds.
  void present(float snowing, const Switches& switches);
  bool on() const { return level_ > 0; }
  float white() const { return float(level_) / float(kLevels); }
  // Whether make has work: copies the draws of the frame that ended asked for.
  bool due() const;
  // Makes them, two a call at the most. `context` records, outside the draws.
  void make(gfx::IRenderDevice& device, gfx::IDeviceContext& context);
  // The GPU must be done with it.
  void release();

  // draw::TextureLoadHook
  void load(draw::GuestTextureLoad& load) override;
  // draw::DrawHook
  uint32_t calls() const override;
  void choose(const draw::DrawHookInfo& draw, draw::DrawChoice& choice) override;
  // The tint is among the system's constants: once a draw that `choose` gave a tinted shader.
  bool changes_constants(const draw::DrawHookInfo&, uint32_t stage, uint64_t) override { return tinted_ && stage == 1; }
  void constants(const draw::DrawHookInfo& draw, draw::DrawConstants& constants) override;
  void before(const draw::DrawHookInfo& draw, draw::DrawEdit& edit) override;

  struct Counts {
    uint64_t textures = 0, copies = 0, given = 0, tinted = 0, tints_waiting = 0;
  };
  const Counts& counts() const { return counts_; }

 private:
  enum Kind : uint8_t {
    kNone = 0,
    kGround,       // the terrain's layers of grass
    kPlant,        // the grass drawn as plants
    kFoliage,      // the scrub
    kUndergrowth,  // the tufts, weeds and ferns of the undergrowth
  };
  static constexpr int kLevels = 16;  // the white goes by sixteenths, each a new copy
  struct Known {
    resources::TextureKey key{};
    // Good in a frame in which a draw bound it (`asked`): the draw path lets go of what nobody binds.
    const draw::HostTexture* texture = nullptr;
    Picture picture;  // what the last draw sampled of it
    Kind kind = kNone;
    uint32_t loads = 0;      // how often the game loaded it
    uint32_t made_from = 0;  // the load its copy was made from
    int level = 0;           // the sixteenth its copy was made at
    bool other = false;      // the draws sample another picture than the one it was made of
    bool failed = false;     // no copy could be made of this load
    uint64_t asked = 0;
    TextureCopy copy;
  };
  static Kind kind_of(const resources::TextureKey& key, const uint8_t* guest, uint64_t bytes);
  Known* find(const uint32_t (&fetch)[6]);
  bool takes_white(Kind kind) const;

  bool wants(const Known& known) const;

  draw::HostSession& session_;
  PictureOf pictures_;
  Switches switches_;
  std::vector<Known> known_;
  float white_ = 0.0f;
  int level_ = 0;
  uint64_t frame_ = 1;
  std::chrono::steady_clock::time_point last_{};
  float tint_[4] = {};  // of the draw between choose and constants
  bool tinted_ = false;
  WhiteGrass pass_;
  Counts counts_;
};

}  // namespace bf::render::weather
