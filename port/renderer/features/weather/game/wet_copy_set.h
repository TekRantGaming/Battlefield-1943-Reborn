// The wet copies of the textures that draws asked for (wet_copies.h says which), and when each is made anew. Apart from
// the draws, so that a test can ask for them.
//
// The rules are NativeXRenderer 0.4.8.14's (MIT, Copyright (c) 2026 Gustavo Garcia: LICENSE-NativeXRenderer).
#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include "../../sky/sky.h"
#include "../wet_bake.h"
#include "texture_copy.h"

namespace bf::render::weather {

class WetCopySet {
 public:
  struct Switches {
    bool surface_model = false;  // native_x_renderer_wet_surface_model
    bool beads_metric = true;    // native_x_renderer_wet_beads_metric: the drops in centimetres
    bool beads_3d = true;
    bool controls_clear = true;
    bool unlit_models = true;  // the vehicles without lamps too
    bool plain = false;        // native_x_renderer_weapon_wet_plain: the gun without drops (Sky::SetWeaponWetPlain)
    // Ours: half of the copies a frame later than the rest. A copy is made in every second frame at 60 a second and more,
    // and without this all of them in the same one (docs/r2d/reborn-ops-speed.md).
    bool in_turns = false;
    // Ours: a vehicle's copy that is only seen from far is made less often (`Asked::pixel`).
    bool far_slower = false;
    // Ours: how much of the wetness shows goes in steps too small to see (not how many drops there are: each of them is
    // there at once, and in steps several would come together). The rain and the hour move it a little in every frame, and
    // with each new number all of a copy was drawn again, not only its runs. Each copy has its steps at another time.
    bool in_steps = false;
  };
  // `pictures`: as in WetCopies.
  explicit WetCopySet(PictureOf pictures) : pictures_(pictures) {}

  // Once a frame, at its end: as WetCopies::present. `on`: there is water to show; `now`: the time, seconds.
  void present(float count, float show, bool on, const Switches& switches, double now);
  // Whether make has work: what the draws of the frame that ended asked for.
  bool due() const { return due_; }
  // Whether the drops lie on the meshes, which must be told then (bake().feed).
  bool meshes() const { return switches_.surface_model || switches_.beads_metric; }

  // A draw samples `picture` of `texture`.
  struct Asked {
    const draw::HostTexture* texture = nullptr;  // good while draws bind it
    Picture picture;
    bool skin = false, vehicle = false, relief_map = false;
    float pixel = 0.0f;  // how much of the model a pixel of the view covers, metres; 0: not known
  };
  struct Given {
    VkImageView view = VK_NULL_HANDLE;  // the wet copy, null: there is none yet
    uint64_t id = 0;                    // the copy's bake; 0: no more copies
  };
  Given ask(const Asked& asked);
  // The texels of a texture were loaded. `another`: it is another picture from now on, which another model may show.
  void load(const draw::HostTexture* texture, VkImage image, bool another);
  // Makes the copies asked for. `context` records, outside the draws.
  void make(Sky& sky, gfx::IRenderDevice& device, gfx::IDeviceContext& context);
  // The GPU must be done with it.
  void release();

  WetBake& bake() { return bake_; }
  gfx::ITexture* made_for(const draw::HostTexture* texture) const;  // its copy, null: there is none yet
  size_t size() const { return copies_.size(); }
  uint64_t made() const { return made_; }    // copies made so far
  uint64_t still() const { return still_; }  // those of them whose picture is the same at any time

 private:
  // The mean colour of a copy's source, read back from the GPU once a load. By it the pass knows whether the copy's
  // picture is the same at any time (Sky::WetCopy, D2203).
  struct Relief {
    enum State : uint8_t { kNotAsked, kAsked, kKnown, kNone } state = kNotAsked;
    uint64_t asked = 0;  // in which frame
    float rgb[3] = {};
    gfx::RefCntAutoPtr<gfx::ITexture> staging;
  };
  struct Copy {
    uint64_t id = 0;                             // its bake's
    const draw::HostTexture* texture = nullptr;  // good while draws bind it (`used`)
    Picture picture;                             // what the last of those draws sampled of it
    bool told = false;                           // the next line, by its first draw
    bool skin = false, vehicle = false, relief_map = false;
    bool asked = false, waited = false;  // `waited`: it was due a frame ago (Switches::in_turns)
    uint32_t failed = 0;
    uint64_t used = 0;
    float count = 0.0f, show = 0.0f;
    double seconds = 0.0;
    int timeless = -1;  // its picture is the same at any time: 1, else 0; -1: not known yet
    Relief relief;
    TextureCopy copy;
    Sky::WetKept kept;  // with what its picture was drawn
    // Its picture is made anew; `source`: what it is made of is another now.
    void anew(bool source) {
      seconds = 0.0, timeless = -1, kept = {};
      if (source) relief = Relief();
    }
  };
  void read_relief(Copy& copy, gfx::IDeviceContext& context);

  PictureOf pictures_;
  Switches switches_;
  float show_for(uint64_t id) const;  // what a copy is drawn with (Switches::in_steps)
  float count_ = 0.0f, show_ = 0.0f;
  double show_since_ = 0.0;  // since when show_ stands still
  bool due_ = false;
  double now_ = 0.0;  // the frame's time
  uint64_t last_make_ = 0;  // the last frame that made any
  uint64_t frame_ = 1, next_id_ = 1, made_ = 0, still_ = 0;
  std::vector<std::unique_ptr<Copy>> copies_;
  WetBake bake_;
};

}  // namespace bf::render::weather
