// The night's lights over the finished picture, before the HUD (D163, D170, D175, D183): with the dark come the level's
// lamps and the models' lamps, what they light, their glass and glow, the lighthouses' beams and the lens flare, and the
// effects' own light (the game's half size layer of smoke, fire and flashes) with what it lights.
//
// NativeXRenderer 0.4.8.12's (night.h; MIT, Copyright (c) 2026 Gustavo Garcia: LICENSE-NativeXRenderer), without its
// comparisons' switches. The programs are in shaders/.
#pragma once

#include <cstdint>
#include <vector>

#include "../weather/gfx/gfx.h"

namespace bf::render::weather {

struct NightSettings {
  float glow = 1.0f;   // the effects' own light, 0 none
  float lamps = 1.0f;  // the lamps' light and glow, 0 none
  // How much darker than the game's day the scene is (1 by day): a surface's own colour is the picture times this.
  float scene_gain = 1.0f;
  float bloom = 1.0f;  // round a lamp's lit glass
  float flare = 1.0f;  // the lens flare of the brightest lamps
  int debug = 0;       // for tests: 1 each pixel's place in the world, 2 the lights alone
  bool whole = false;  // for tests: the whole picture drawn, also where no lamp reaches
  // The air that shows the lights (D529), a metre: the haze at the sea [0], thinning with height over [1] metres, the
  // storm's low mist [2] over [3], the sea's height [4], the rain's scatter [5]; and the share of a light's range its
  // glow in the air reaches [6]. All 0: nothing is drawn in the air.
  float air[7] = {};
};

// A point light, or a spot with a direction.
struct NightLight {
  float position[3] = {};
  float range = 0.0f;       // metres
  float color[3] = {};      // linear, times the strength
  float cos_outer = -1.0f;  // a spot: no light beyond this angle from its axis
  float direction[3] = {};  // a spot's axis (unit), else 0
  float cos_inner = 1.0f;   // a spot: its full light within this angle
};

// A lamp's bulb on the picture.
struct NightSprite {
  float uv[2] = {};      // texture coordinates of the picture
  float radius[2] = {};  // in them: the bloom's reach
  float depth = 0.0f;    // 0.1 / distance: what is nearer hides it
  float color[3] = {};   // linear, times the strength
  float world[3] = {};
  float bulb = 0.1f;   // its radius in metres: the surface within it glows
  float flare = 0.0f;  // its lens flare's strength, 0 to 1 (the first four)
};

struct NightFrame {
  // The view's depth at its end and the world's from before the first person weapon, each with the share of its texture
  // that the picture's texture covers. The nearer of the two counts: on foot the first holds only the weapon.
  gfx::ITextureView* depth = nullptr;
  float depth_uv[2] = {1.0f, 1.0f};
  gfx::ITextureView* world = nullptr;
  float world_uv[2] = {1.0f, 1.0f};
  // The effects' layer alone, with its mips (Subtract).
  gfx::ITextureView* glow = nullptr;
  float glow_uv[2] = {1.0f, 1.0f};
  // The camera: the picture's texture coordinates to NDC (uv * xy + zw), the world from clip x, y and w
  // (inverse x ((x, y, w) - t)), and the eye.
  bool camera = false;
  float to_ndc[4] = {};
  float inverse[3][3] = {};
  float inverse_t[3] = {};
  float eye[3] = {};
  const NightLight* lights = nullptr;
  uint32_t light_count = 0;
  const NightSprite* sprites = nullptr;
  uint32_t sprite_count = 0;
};

class Night {
 public:
  static constexpr uint32_t kMaxLights = 96, kMaxSprites = 64;
  static constexpr uint32_t kTilesX = 16, kTilesY = 9;  // the picture's tiles, each with its own lights

  // `texture`, the finished picture, lit in place through its view `target`. False when it was left as it is.
  bool Apply(gfx::IRenderDevice* device, gfx::IDeviceContext* context, gfx::ITexture* texture,
             gfx::ITextureView* target, const NightFrame& f, const NightSettings& s);
  // `layer` less `before` (null: nothing), never under nothing, into `target`; the three of one size.
  bool Subtract(gfx::IRenderDevice* device, gfx::IDeviceContext* context, gfx::ITextureView* layer,
                gfx::ITextureView* before, gfx::ITextureView* target);
  void Release() { *this = Night(); }
  // The parts of the picture the last Apply drew when lamps alone changed it, else those of an earlier one.
  const std::vector<gfx::Rect>& areas() const { return areas_; }

 private:
  struct Pass {
    gfx::RefCntAutoPtr<gfx::IPipelineState> pipeline;
    gfx::RefCntAutoPtr<gfx::IShaderResourceBinding> binding;
    gfx::TEXTURE_FORMAT format{};
    bool failed = false;
  };
  bool make_constants(gfx::IRenderDevice* device);
  // The pass of a pixel program over a target of this format; null when it cannot be made.
  Pass* pass_for(Pass& pass, gfx::IRenderDevice* device, const char* program, gfx::TEXTURE_FORMAT format);
  bool search_lights(gfx::IRenderDevice* device, gfx::IDeviceContext* context, const NightFrame& f, bool history);
  bool see_lamps(gfx::IRenderDevice* device, gfx::IDeviceContext* context, const NightFrame& f, uint32_t sprites);
  bool copy_picture(gfx::IRenderDevice* device, gfx::IDeviceContext* context, gfx::ITexture* texture, const gfx::Rect* part);

  gfx::RefCntAutoPtr<gfx::IBuffer> constants_;
  Pass picture_, seen_, subtract_, search_;
  gfx::RefCntAutoPtr<gfx::ITexture> copy_;
  std::vector<gfx::Rect> areas_;  // of the picture, that the lamps change
  gfx::RefCntAutoPtr<gfx::ITexture> lamps_seen_;                    // kMaxSprites x 1
  gfx::RefCntAutoPtr<gfx::ITexture> effect_lights_, last_effect_lights_;  // 4 x 2
  uint64_t passes_ = 0, searched_ = 0;  // Apply's calls, and the last that searched
};

}  // namespace bf::render::weather
