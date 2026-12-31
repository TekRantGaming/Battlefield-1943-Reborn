// The rain, its splashes, the drips, the snow, the sleet and the lightning's bolts, over the view with its first person
// weapon and before the lens. NativeXRenderer 0.4.8.12's ApplyWeatherParticles (renderer.cpp; MIT, Copyright (c) 2026
// Gustavo Garcia: LICENSE-NativeXRenderer) round WeatherSphere's particles (../particles.h, ../weather_emitters.h;
// NOTICE).
#pragma once

#include <cstdint>
#include <future>

#include "../../api/api.h"
#include "../../sky/sky.h"
#include "../particles.h"
#include "scene_view.h"
#include "weather_settings.h"

namespace bf::render::weather {

class Falling {
 public:
  // The scene as the pass draws into it.
  struct Scene {
    gfx::ITexture* color = nullptr;
    gfx::ITextureView* depth = nullptr;
    gfx::ITextureView* world_depth = nullptr;  // before the weapon's, the depth's size (null: none)
    uint32_t width = 0, height = 0;            // the view's part of the targets
    float color_uv[2] = {1.0f, 1.0f}, depth_uv[2] = {1.0f, 1.0f};
  };
  struct View {
    SceneCamera camera;
    float width = 0.0f, height = 0.0f;
  };
  // Once a frame. The particles are 17 MB on the card: they are made on a thread of their own when rain or snow is on
  // its way, so that no frame waits for them. The original makes them in the first frame of the rain.
  void make_ahead(gfx::IRenderDevice& device, const api::WorldState& world);
  // Works out what falls now. False: nothing can be drawn. `fog_in`: the fog's last inputs (the terrain, the eye, the
  // surface mask); `fog_fresh`: the fog's pass ran in these two frames, so its weather is this world's. `flash_level`:
  // native_x_renderer_flash_level.
  bool plan(const Sky& sky, const View& view, const api::WorldState& world, const Sky::Inputs& fog_in, bool fog_fresh,
            int flash_level, const WeatherSettings& settings);
  // What was worked out draws nothing at all, no weather, no bolt and none in flight: the pass can be left out.
  bool nothing();
  // False also while the particles are still being made.
  bool draw(gfx::IRenderDevice& device, gfx::IDeviceContext& context, Sky& sky, const Scene& scene);
  void release();

  const float* eye() const { return in_.eye; }
  // The drops' rings for the fog's puddles, null before the first draw.
  gfx::IBufferView* rings() const { return state_ == 1 ? particles_.RingsView() : nullptr; }
  uint32_t drawn() const { return drawn_; }  // bit 0 rain, bit 1 snow: what the last frame drew
  void none_drawn() { drawn_ = 0; }

 private:
  WeatherParticles particles_;
  int state_ = 0;            // 1 made, -1 cannot be
  std::future<bool> making_;  // after particles_: its end waits for the thread
  void make(gfx::IRenderDevice& device);
  WeatherParticles::Inputs in_;
  WeatherParticles::Emitter emitters_[WeatherParticles::kEmitters];
  int count_ = 0;
  float points_[2][8] = {};
  bool bolts_ = false, bolts_near_ = false, weather_ = false;
  bool copy_scene_ = false, clear_water_ = false, under_weapon_ = false, use_world_depth_ = false, unbent_ = false;
  float carries_[WeatherParticles::kEmitters] = {};
  double last_seconds_ = -1.0, bolt_start_[2] = {-1.0, -1.0};
  int next_bolt_ = 0;
  uint32_t drawn_ = 0, kinds_ = 0;
};

// The clouds' base in the world (m).
float cloud_base(const Sky& sky, const api::WorldState& world, const float eye[3], bool from_the_sea);

}  // namespace bf::render::weather
