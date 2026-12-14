// NativeXRenderer - the frame's terrain, and its ground height asked at a point (internal).
//
// Battlefield 1943's terrain (Frostbite 1) is drawn in patches by one vertex shader that reads a 16-bit integer grid
// position per vertex and the height from a 2048 x 2048 k_16_FLOAT heightmap (its only vertex texture):
//   uv = grid * c22.xy + c22.zw;  world = (grid.x, height(uv), grid.y) * c20.xyz + c21.xyz;  clip = c12..c15 . world.
// DrawPath::CaptureTerrain keeps, from the main view's terrain draws of the frame, those constants, the heightmap's host
// view, the draws' host viewports, scissors, depth test and NDC transforms (TerrainFrame): the sky's and the fog's ground,
// the night's lights' camera, the Christmas event's pieces on the ground. At the end of the opaque draws (the ambient
// occlusion's moment, D132) TerrainProbe reads the ground's height at a point asked for from the heightmap, on the GPU,
// and has it a few frames later: the developer camera tour's (GroundProbe) and the turned shadows' pivot (CameraGround,
// D205). D431: these were the grass prototype's (grass.h, removed for the game's own undergrowth, D430).

#pragma once

#include <array>
#include <cstdint>

#include "Buffer.h"
#include "DeviceContext.h"
#include "GraphicsTypes.h"
#include "PipelineState.h"
#include "RefCntAutoPtr.hpp"
#include "RenderDevice.h"
#include "ShaderResourceBinding.h"
#include "Texture.h"
#include "TextureView.h"

namespace native_x_renderer {

// The frame's terrain as its draws had it (DrawPath::CaptureTerrain).
struct TerrainFrame {
  bool valid = false;
  float wvp[4][4] = {};  // c12..c15: clip = row . (world, 1)
  float scale[4] = {}, offset[4] = {}, uv[4] = {};  // c20, c21, c22
  float ndc_scale[3] = {}, ndc_offset[3] = {};
  Diligent::Viewport viewport;
  Diligent::Rect scissor;
  uint8_t depth_func = 0;  // Diligent's COMPARISON_FUNCTION
  bool depth_clip = true;  // false: depth clamped (the world's near plane is 21 m; nearer ground is clamped)
  Diligent::RefCntAutoPtr<Diligent::ITextureView> height;
  uint32_t height_size = 0;
  bool height_unorm = false;  // guest k_16: the host texture holds its bits as R16_FLOAT (terrain.cpp's Texel)
  uint64_t vertex_shader = 0;
  uint32_t draws = 0;  // terrain draws this frame
  // The depth partitions (Battlefield 1943 draws the terrain with one projection and viewport depth range for
  // 0.1 to 7.5 m, [1, 0.0133], and others further away, the stored depth being 0.1 / distance in all): each its own
  // world-view-projection and viewport. What is drawn on the ground is drawn once in each, clipped to its depth range.
  struct Partition {
    float wvp[4][4] = {};
    Diligent::Viewport viewport;
    Diligent::Rect scissor;
    float ndc_scale[3] = {}, ndc_offset[3] = {};
    uint32_t draws = 0;
    int only_model = -1;  // (the Christmas models' draw: that model alone here, D421's hats in a head's partition)
  };
  std::array<Partition, 4> partitions;
  uint32_t partition_count = 0;
  void Reset() {
    valid = false;
    height.Release();
    draws = 0;
    partition_count = 0;
  }
};

// The ground's height at a point asked for (GroundProbe, CameraGround), from the frame's terrain (above).
class TerrainProbe {
 public:
  bool Initialize(Diligent::IRenderDevice* device);
  // At the end of the main view's opaque draws, with this frame's terrain: an answer due is read (never waiting for
  // the GPU), and a point asked for and not yet sent is measured. True if it dispatched its pass.
  bool Run(Diligent::IDeviceContext* context, const TerrainFrame& terrain, uint64_t frame);

 private:
  Diligent::RefCntAutoPtr<Diligent::IBuffer> constants_, result_, read_;
  Diligent::RefCntAutoPtr<Diligent::IPipelineState> pso_;
  Diligent::RefCntAutoPtr<Diligent::IShaderResourceBinding> srb_;
  bool sent_ = false;      // a measure copied to read_, not read yet
  uint64_t read_at_ = 0;   // the frame from which it is read
};

}  // namespace native_x_renderer
