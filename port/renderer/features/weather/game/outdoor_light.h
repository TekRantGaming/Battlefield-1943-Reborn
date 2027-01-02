// The game's own light by our sky: the hour's colours on the constants of its lit shaders, its shadows turned to the
// sky's sun, its painted sky and its effects dimmed with the hour. A hook on the draws' constants.
//
// This is NativeXRenderer 0.4.8.12's SetOutdoorLight, LatchShadowTurn and ApplyOutdoorLight (draw.cpp; D190, D198, D218,
// D239, D241 to D245; MIT, Copyright (c) 2026 Gustavo Garcia: LICENSE-NativeXRenderer), its developer switches at their
// defaults, and 0.4.8.14's smoke that is seen against our sky (D672). What the light is for an hour and a weather comes
// from the sky (WeatherSphere's: ../../sky/sky.h, NOTICE); weather_frame.cpp sets it once a frame.
#pragma once

#include <array>
#include <cstdint>
#include <limits>

#include "../../../draw/src/host_draw.h"
#include "effect_light.h"
#include "scene_view.h"
#include "water_effects.h"

namespace bf::render::weather {

// The light of a frame: factors on the game's own.
struct OutdoorLight {
  bool on = false;
  float key[3] = {1.0f, 1.0f, 1.0f};
  float sky[3] = {1.0f, 1.0f, 1.0f};
  float ground[3] = {1.0f, 1.0f, 1.0f};
  // The light and its shadows come from there (radians; the azimuth from the world's +z toward +x).
  bool turn = false;
  float azimuth = 0.0f, elevation = 0.0f;
  // The game's own sky is drawn: its colour takes `painted`.
  bool game_sky = false;
  float painted[3] = {1.0f, 1.0f, 1.0f};
  float steep = 0.0f;  // toward the overhead light of heavy cloud, 0 to 1
  float sea = -1.0f;   // what the sea's own light takes; under 0 the key's brightness
  float sea_gleam = -1.0f;  // what the sun's gleam on the sea takes; under 0 as its other light
  // The clouds take some of the sun: the light of the effects that are water takes `effect`, and that of smoke and dust.
  bool effect_water = false, effect_smoke = false;
  EffectLight effect;
  // The fog lies under the things one can see through and not over them (Frame::set_fog_first): how much of each a metre of
  // the fog hides. 0: the fog lies over them, and they fade by the map's own range alone.
  float fog_a_metre = 0.0f;
};

class OutdoorLightHook final : public draw::DrawHook {
 public:
  struct Switches {
    bool own_glass_reflection = false, own_sea_reflection = false, own_sea_sky = false;
    bool sea_game_light = true;      // native_x_renderer_sea_game_light
    bool ground_relief = true, ground_relief_game_sun = true;
    float ground_relief_strength = 0.5f, ground_relief_game_sun_weight = 1.0f, ground_relief_terrain_weight = 1.0f;
    bool sun_source = true;
    int flash_level = 0;             // api::FlashLevel
    bool own_sky = false;            // our sky is drawn in place of the game's
    float effects_sky_light = 1.8f;  // native_x_renderer_effects_sky_light (D672)
  };

  explicit OutdoorLightHook(draw::HostSession& session) : session_(session) {}

  // Once a frame, before its first draw. `sea_level`: the sea's height, NaN while it is not known. `listen`: take the
  // cameras and the cascades of the game's lit draws also while the light is off.
  void set(const OutdoorLight& light, const Switches& switches, float sea_level, bool listen);
  void present() { ++frame_; }
  // The camera of the game's lit draws in the world, and the frame it was seen in; false before any.
  bool world_camera(float eye[3], uint64_t* frame) const;
  // A lit draw of the world has been seen.
  bool in_world() const { return seen_valid_; }
  uint64_t frame() const { return frame_; }
  // Told of every texture the game loads, also while no light is on.
  WaterEffects& water() { return water_; }
  const WaterEffects& water() const { return water_; }

  // draw::DrawHook
  uint32_t calls() const override {
    if (!wanted_) return 0u;
    const bool choose = light_.effect_water && !light_.effect_smoke && water_.known();
    return uint32_t(draw::kHookConstants) | (choose ? uint32_t(draw::kHookChoose) : 0u);
  }
  // A draw with foam in it takes the shader that lights the foam alone (MakeWaterPixelShader).
  void choose(const draw::DrawHookInfo& info, draw::DrawChoice& choice) override;
  // Reads of the lit draws what the light needs itself: the game's light, the camera, the cascades.
  bool changes_constants(const draw::DrawHookInfo& info, uint32_t stage, uint64_t hash) override;
  void constants(const draw::DrawHookInfo& info, draw::DrawConstants& c) override;

  struct Counts {
    uint64_t asked = 0, changed = 0, lit = 0, receivers = 0, casters = 0, casters_unknown = 0, effects = 0,
             found_receivers = 0;
    // Of the effects, the draws whose foam takes the clouds, those that wait for its shader's pipeline, and the stages of smoke
    // and dust that do.
    uint64_t water = 0, water_waiting = 0, smoke = 0;
    double ask_ns = 0.0, change_ns = 0.0;  // of one, the mean of one in 256
  };
  Counts counts() const {
    Counts out = counts_;
    out.ask_ns = asking_.mean(), out.change_ns = changing_.mean();
    return out;
  }
  bool turned() const { return turn_.on; }

 private:
  // Where a draw of an effect has the light that falls on it. 255: not there.
  struct EffectRegisters {
    uint8_t key = 255, top = 255, bottom = 255, part_of_both = 255, part_of_key = 255;
  };
  // What the shaders not in the light table are to it.
  enum What : uint8_t {
    kNothing = 0,
    kGlass = 1,      // the window glass
    kPaintedSky = 2,
    kFlash = 4,      // an effect that may flash the screen
    kEffect = 8,     // smoke, dust and flames
    kFoam = 16,      // the sea's foam and spray
    kSea = 32,
  };
  struct Known {
    uint64_t hash = 0;
    const LightConstants* row = nullptr;
    uint8_t what = kNothing;
    uint8_t receiver = 255;  // a receiver the table does not list: its cascades' transforms (D218)
    uint8_t tries = 0;
    uint8_t ground = 0;      // draw::ground_kind of a pixel shader
    bool lit = false;        // the shader reads one of the light's constants of `row`
    bool lights_effects = false;  // a vertex shader of effects (kEffectBlock)
    const WaterEffects::Shader* effect = nullptr;  // a pixel shader of effects
  };
  static constexpr size_t kKnown = 1024;
  Known& known(uint64_t hash, uint32_t stage, const bf_shaders::ShaderAnalysis& analysis);
  static uint8_t what_of(uint64_t pixel_hash);
  // What of `what` a draw is by its blending and its target; kNothing for an effect that keeps its colour.
  uint8_t own_of(uint8_t what, const draw::DrawHookInfo& info, bool& before_sky) const;

  // What is to be done to the constants of a draw's stage.
  struct Change {
    enum Kind : uint8_t {
      kNothingToDo = 0,
      kCaster = 1,    // rows 0 to 2 by the turn of `cascade`
      kReceiver = 2,  // the cascades' transforms from `receiver` on
      kLight = 4,     // the light's constants of the row
      kOwn = 8,       // register 0, by `own`, one of What
      kEffectLight = 16,  // an effect's sun and sky, by `effect`
      kWaterLight = 32,   // the foam's light in a draw with the shader for it
      kInFog = 64,        // from where to where a thing one can see through fades
    };
    uint8_t kinds = kNothingToDo;
    uint8_t cascade = 0, receiver = 255, own = kNothing;
    uint8_t range = 0;        // kInFog: where it stands, 0 nowhere
    bool before_sky = false;  // kEffect: seen against our sky (D672)
    EffectRegisters effect;   // kEffectLight
    const Known* shader = nullptr;
    uint32_t stage = 0;
    uint64_t hash = 0;
  };
  Change look(const draw::DrawHookInfo& info, uint32_t stage, uint64_t hash);
  int cascade_of(const float* rows) const;  // a caster's matrix is of one of the three cascades; -1: of none
  void change_own(draw::DrawConstants& c, uint8_t own, bool before_sky) const;
  void change_light(draw::DrawConstants& c, const Known& k) const;
  void change_effect(draw::DrawConstants& c, const EffectRegisters& at) const;
  void change_range(draw::DrawConstants& c, uint32_t at) const;
  bool smoke_takes(const draw::DrawHookInfo& info, const WaterEffects::Shader* effect);
  void change_water(const draw::DrawHookInfo& info, draw::DrawConstants& c);

  void latch_turn();
  void turn_rows(draw::DrawConstants& c, uint32_t reg, const float by[3][4]) const;
  void ground_relief(draw::DrawConstants& c, const LightConstants& row, float v[4], uint8_t kind) const;
  bool lower_light(uint8_t kind, float v[3], float& more) const;

  draw::HostSession& session_;
  OutdoorLight light_;
  Switches switches_;
  float sea_level_ = std::numeric_limits<float>::quiet_NaN();
  bool wanted_ = false;
  uint64_t frame_ = 0;
  std::array<Known, kKnown> known_[2];

  float game_light_[3] = {};
  bool game_light_valid_ = false;
  float world_camera_[3] = {};
  uint64_t world_camera_frame_ = 0;
  bool world_camera_valid_ = false;
  // The cascades' transforms of the last draw's vertex shader, of the frame's, and those a lit draw with the world's
  // camera had, with that camera.
  float draw_shadow_[3][3][4] = {}, frame_shadow_[3][3][4] = {}, seen_shadow_[3][3][4] = {};
  bool draw_shadow_valid_ = false, seen_valid_ = false;
  uint64_t frame_shadow_frame_ = ~0ull;
  float seen_camera_[3] = {};
  // The frame's turn: what a caster's and a receiver's rows are multiplied by, and the inverse of the game's cascades.
  struct Turn {
    bool on = false;
    float direction[4] = {};  // the light's, fourth 1 once it is set
    float caster[3][3][4] = {}, receiver[3][3][4] = {}, inverse[3][3][3] = {};
  } turn_;
  // The last answer of lower_light for each kind of ground, and what it was asked.
  struct Relief {
    uint8_t kind = 0;
    bool on = false;
    float asked[7] = {}, v[3] = {}, more = 1.0f;
  };
  mutable Relief relief_[2];
  float range_[3] = {};  // the map's own range of what one can see through, as the last effect had it
  WaterEffects water_;
  const WaterEffects::Picture* foam_in_ = nullptr;  // the draw has the shader for foam: its map's picture
  Change change_;  // the answer that `constants` has not come for yet
  Counts counts_;
  struct Timed {
    uint64_t times = 0;
    double ns = 0.0;
    double mean() const { return times ? ns / double(times) : 0.0; }
  } asking_, changing_;
};

}  // namespace bf::render::weather
