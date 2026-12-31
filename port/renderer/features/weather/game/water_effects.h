// Which of the game's effects are water: the rings and the foam round a swimmer and round things that fall into the sea, the
// foam of a shell in it and the streaks beside a boat. The game draws every effect of a map from one picture that holds them
// all, often smoke and foam in one draw, so water is known by its place in that picture (docs/r2d/sky.md, "The golden sea in
// a storm"). Each map packs its own, so the picture is known by its content when the game loads it. A texture pack or a
// larger picture changes what a draw samples and neither these bytes nor the places.
//
// One thread at a time, the one that draws.
#pragma once

#include <cstdint>
#include <vector>

#include "../../../draw/src/host_draw.h"

namespace bf::render::weather {

class WaterEffects final : public draw::TextureLoadHook {
 public:
  // An effect's pixel shader; null for any other.
  struct Shader {
    uint64_t hash;
    uint8_t picture;  // the fetch constant of its picture
    uint8_t place;    // the interpolator whose xy is the place in the picture
  };
  static const Shader* shader(uint64_t pixel_hash);

  // A map's picture of the effects: the XXH3 of its first level as guest memory has it, and the water's places in it: where
  // each begins and its size, as parts of the picture.
  static constexpr uint32_t kPlaces = 3;
  struct Picture {
    uint64_t content;
    float places[kPlaces][4];  // all 0: the map has one less
  };
  static const Picture* picture(const resources::TextureKey& key, const uint8_t* guest, uint64_t bytes);

  // draw::TextureLoadHook
  void load(draw::GuestTextureLoad& load) override;
  // The picture a draw takes its effects from. Null for one without water, and as long as the game has not loaded it.
  const Picture* picture_of(const Shader& shader, const uint32_t (*fetch)[6]) const;
  // Whether a draw has an effect of the water's. `emitters`: the vertex shader's table of the draw's emitters, whose rows have
  // their places as they are here. It can name one of an earlier draw behind its own: then there is no pixel of it.
  static bool has_water(const Picture& picture, const float* emitters);
  static constexpr uint32_t kEmitters = 5, kEmitterRegisters = 180;  // the first register of that table, and how many

  size_t known() const { return known_.size(); }

 private:
  struct Known {
    uint32_t page;  // where it lies in the guest's memory
    const Picture* picture;
  };
  std::vector<Known> known_;
};

}  // namespace bf::render::weather
