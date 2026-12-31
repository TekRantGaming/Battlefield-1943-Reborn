// What the files of the Christmas event's drawing share (docs/r2d/event.md).
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "../api/api.h"
#include "../sky/sky.h"
#include "../weather/common.h"
#include "../weather/gfx/gfx.h"

#define REXLOG_INFO(...) ::bf::render::weather::say(__VA_ARGS__)
#define REXLOG_WARN(...) ::bf::render::weather::warn(__VA_ARGS__)
#define REXLOG_ERROR(...) ::bf::render::weather::fail(__VA_ARGS__)

namespace bf::render::event {

using api::NightLamp;
using api::NightRoom;
using weather::SkyLight;
using weather::SkyLightUnderClouds;

// The level's terrain as this frame's draws have it: its heightmap and the camera of each depth partition.
struct TerrainFrame {
  struct Partition {
    float wvp[4][4] = {};
    float ndc_scale[3] = {}, ndc_offset[3] = {};
    gfx::Viewport viewport;
    gfx::Rect scissor;
    int only_model = -1;  // the one model this partition draws (a camera only it was seen with); -1: all
  };
  bool valid = false;
  uint8_t depth_func = 0;  // as gfx::COMPARISON_FUNCTION
  float scale[4] = {}, offset[4] = {}, uv[4] = {};  // c20, c21, c22
  float height_decode = 0.0f;  // how the view holds the guest's 16 bits (weather::height_decode)
  uint32_t height_size = 0;
  gfx::ITextureView* height = nullptr;
  std::array<Partition, 8> partitions;
  uint32_t partition_count = 0;
};

// What a pipeline of the event draws into, and how it tests the depth (gfx::COMPARISON_FUNCTION).
struct Into {
  gfx::TEXTURE_FORMAT color = gfx::TEX_FORMAT_UNKNOWN, depth = gfx::TEX_FORMAT_UNKNOWN;
  uint8_t depth_func = 0;
  uint32_t samples = 1;
  auto operator<=>(const Into&) const = default;
};
inline Into into(gfx::ITextureView* color, gfx::ITextureView* depth, uint8_t depth_func) {
  return {color->GetDesc().Format, depth->GetDesc().Format, depth_func, color->GetTexture()->GetDesc().SampleCount};
}
// Takes a pipeline's description, which lasts as long as the call: to make it now, or to have it made ahead.
using Described = std::function<void(const gfx::GraphicsPipelineStateCreateInfo&)>;
// The recipes of the pipelines a level begins with (gfx::IRenderDevice::make_ahead).
using Recipes = std::vector<std::string>;

}  // namespace bf::render::event
