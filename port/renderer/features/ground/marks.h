// The marks on the ground (docs/r2d/hud.md): what they are drawn with, the same for the rings (rings.h) and the drawing
// (decal.h). Both lie on the terrain's own heightmap, are drawn once in each of the terrain's depth partitions, and are
// lit as the open ground facing up is.
//
// From NativeXRenderer 0.4.8.12 (terrain.h's TerrainFrame and what renderer.cpp hands to the two passes): MIT,
// Copyright (c) 2026 Gustavo Garcia.
#pragma once

#include <cstdint>
#include <span>

#include "../weather/gfx/gfx.h"

namespace bf::render::features::ground {

// The light of the sky under its clouds now (sky.h's SkyLightUnderClouds).
struct Daylight {
  float key[3] = {}, sky[3] = {};
  float sun_elevation = 0.0f;  // degrees; below 0 the sun is down
  float sun_turn = 0.0f;       // degrees it has gone round since noon
};

// The terrain as the view's draws had it: the constants of its heightmap, and its camera in each depth partition.
struct Terrain {
  float scale[4] = {}, offset[4] = {}, uv[4] = {};  // the vertex shader's c20, c21, c22
  uint32_t height_size = 0;
  uint8_t depth_compare = 0;  // a VkCompareOp
  struct Part {
    float wvp[4][4] = {};  // clip = row . (world, 1)
    float ndc_scale[3] = {}, ndc_offset[3] = {};
    gfx::Viewport viewport;
    gfx::Rect scissor;
  };
  Part parts[4];
  uint32_t part_count = 0;
};

struct Scene {
  const Terrain* terrain = nullptr;
  gfx::ITextureView* height = nullptr;  // the terrain's heightmap; null: none this frame
  float height_decode = 0.0f;           // weather::height_decode: how its texels hold the guest's 16 bits
  Daylight light;
  float noon_azimuth = 0.0f;  // degrees
  // The game's shadow map and its three cascades' rows; null when it has none this frame.
  gfx::ITextureView* shadow = nullptr;
  const float (*cascades)[3][4] = nullptr;
  // With host MSAA the colour is multisampled, and for the drawing the depth too, with as many samples. The rings read
  // the depth in their shader, one sample a pixel.
  gfx::ITexture* color = nullptr;
  gfx::ITexture* depth = nullptr;
};

// What a pipeline of the marks draws into. The rings have no depth of the pipeline's: their shader reads it.
struct Into {
  gfx::TEXTURE_FORMAT color = gfx::TEX_FORMAT_UNKNOWN, depth = gfx::TEX_FORMAT_UNKNOWN;
  uint32_t samples = 1;
  uint8_t depth_compare = 0;  // as Terrain's
  bool operator==(const Into&) const = default;
};

// The game lights its world about twice what the sky measures.
inline constexpr float kSunGain = 1.8f, kSkyGain = 0.9f;

// A channel of the sky's light as the marks take it: 0 to 4, and 1 for what is no number.
float light_channel(float value);
gfx::RefCntAutoPtr<gfx::IShader> make_shader(gfx::IRenderDevice& device, gfx::SHADER_TYPE type, const char* name,
                                             std::span<const uint32_t> words);
// The eye of a view: where its x, y and w rows are all 0 (clip = row . (world, 1)). False when they have no such point.
bool eye_of(const float (&wvp)[4][4], float (&eye)[3]);

}  // namespace bf::render::features::ground
