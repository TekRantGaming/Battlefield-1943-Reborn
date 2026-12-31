// The night's lamps and lit rooms from frame to frame: which of the level's lamps still stand, where the models with
// lamps are in the view, and which buildings' rooms are lit.
//
// The rules are NativeXRenderer 0.4.8.12's (renderer.cpp: NoteIntactPart, ReportNightModelDraw, BuildNightCamera's
// lamps, ApplyFog's rooms and the frame's end; draw.cpp's model lamps and intact parts; MIT, Copyright (c) 2026 Gustavo
// Garcia: LICENSE-NativeXRenderer).
#pragma once

#include <chrono>
#include <cstdint>
#include <vector>

#include "../../api/api.h"
#include "../../game/frame.h"
#include "../../sky/sky.h"

namespace bf::render::weather {

class NightLamps {
 public:
  // The frame's end: the lists Reborn gave since, and each lamp a step on or off. `unlit`: the listed models without
  // lamps count too (native_x_renderer_wet_unlit_models): the nearest of all of them is the player's own.
  void present(bool unlit);
  // What the next frame's draws are looked at for: the models with lamps, the parts of what stands.
  void set(bool models, bool parts) { want_models_ = models, want_parts_ = parts; }
  void drawn(const features::DrawInfo& info, uint32_t classes) {
    if ((!want_models_ && !want_parts_) || !info.main_view || !info.indexed || !info.depth_write ||
        !info.vertex_registers || !(classes & features::kClassOutputSized)) {
      return;
    }
    look(info);
  }
  bool any() const { return !lamps_.empty() || !models_.empty(); }

  // The lamps that are lit now, the level's and those of the models this frame drew, seen from `eye`.
  void lit(const float eye[3], std::vector<api::NightLamp>& out);
  // The rooms lit in this frame's view, each at its strength.
  const std::vector<api::NightRoom>& rooms(const Sky::Inputs& view);

  struct Counts {
    uint64_t parts = 0, model_draws = 0, models_lit = 0;
    uint32_t lamps = 0, lamps_out = 0, rooms = 0, rooms_lit = 0;  // as of the last frame
  };
  const Counts& counts() const { return counts_; }

 private:
  struct Lamp {
    api::NightLamp lamp;
    uint64_t standing = 0, base = 0;  // the frame its part and its object's base were drawn last
    uint32_t missing = 0;             // the frames the base was drawn without the part
    float weight = 1.0f;
  };
  struct Room {
    api::NightRoom room;
    uint64_t standing = 0;
    uint32_t missing = 0;  // the frames its top was in view without its building's part
    float weight = 0.0f;
  };
  struct ModelDraw {
    uint32_t index_count;
    float rows[3][4];  // its place: the world from the model
  };
  // Where a model was seen, to know whether it moves.
  struct Track {
    double at[3];
    double seen, moved;  // seconds
  };

  void look(const features::DrawInfo& info);
  void part(size_t which, const float (*places)[3], uint32_t count);  // `which` of parts_
  void list_uses();
  bool lights_on(const ModelDraw& draw, const float eye[3], double now);
  const api::NightModelLamps* model_of(uint32_t index_count) const;

  uint64_t frame_ = 1;
  bool want_models_ = false, want_parts_ = false, unlit_ = false;
  uint32_t lamps_version_ = 0, models_version_ = 0, rooms_version_ = 0;
  std::vector<Lamp> lamps_;
  std::vector<Room> rooms_;
  std::vector<api::NightModelLamps> models_;
  std::vector<uint32_t> model_counts_;  // the index count of each of models_
  std::vector<uint32_t> parts_;  // the index counts of the parts that stand, sorted
  // What a part's draw says something of: the rooms and lamps of parts_[i] are uses_[uses_from_[i]] up to uses_from_[i + 1], along x.
  struct Use {
    float at[3];
    uint32_t index;
    bool room, standing, base;
  };
  std::vector<Use> uses_;
  std::vector<uint32_t> uses_from_;
  std::vector<ModelDraw> draws_;
  std::vector<Track> tracks_;
  std::chrono::steady_clock::time_point start_{};
  std::vector<api::NightRoom> lit_rooms_;
  Counts counts_;
};

}  // namespace bf::render::weather
