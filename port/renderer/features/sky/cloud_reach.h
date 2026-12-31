// Where the clouds can be: a map the clouds' march asks before it reads a sample's clouds. Ours: neither NativeXRenderer
// nor WeatherSphere has it (docs/r2d/sky.md, "What the clouds cost").
//
// In fair weather nine of ten samples of the march lie in empty air: over the tops of the low clouds, between the clouds,
// under their feet. Each took three to seven reads of the noise to find that out, and those samples, not the light, were
// what the clouds cost. The map says it with one read.
//
// It is 512 x 512 cells, each 246 of the layer's metres wide, round the eye, in the plan the clouds are read in (their
// drift and their lean with the wind are in it, so the map drifts with them). A cell holds the lowest and the highest
// height at which the cumulus can have any density, and whether the broken deck can be there. These are bounds, not
// averages: each step from the noise to a column's base, depth and profile only grows with what it is given, so the most
// of the noise over a cell gives the most of the cloud (../weather/shaders/cloud_reach.glsl). A sample outside of them has
// none, and the march goes on to the next one as it did. The picture is the same.
//
// The map is made again when the clouds have changed as far as it allows for: about every three seconds by their own slow
// change, after two kilometres of flight, and when the weather moves the cover by a hundredth. The storm's cloud is another
// one: in a square round it cloud can be anywhere, and the march ends in it soon.
//
// BF_FEATURES_QUICK_CLOUDS=0 leaves it out, BF_FEATURES_CLOUD_TILES=0 the tiles alone.
#pragma once

#include <cstdint>
#include <vector>

#include "../weather/gfx/gfx.h"

namespace bf::render::weather {

struct SkyConstantBlock;

class CloudReach {
 public:
  // On the noise's own thread: the most of the noise over what a cell reads of it. `shape` is the shape volume's third
  // level, 32 texels a side; `weather` the weather map, 512. Both RGBA8.
  void Gather(const std::vector<uint8_t>& weather, const std::vector<uint8_t>& shape);
  void Load(gfx::IRenderDevice* device);  // its textures from that, on the thread that draws

  // Once a frame, before the clouds are marched with these constants: whether the map can be asked, and the map made again
  // where it has to be.
  void Prepare(gfx::IDeviceContext* context, const SkyConstantBlock& k, gfx::IBuffer* sky_constants, bool on, bool tiles);
  // The empty steps before and behind all cloud, for each 8 x 8 texels of a march of this size (weather/shaders/cloud_tiles.glsl):
  // after Prepare, for an eye well under the layer. Without it tiles() is a texture that nobody reads.
  void Tiles(gfx::IDeviceContext* context, gfx::IBuffer* sky_constants, uint32_t width, uint32_t height);
  gfx::ITextureView* tiles() const { return tiles_ ? tiles_->GetDefaultView(gfx::TEXTURE_VIEW_SHADER_RESOURCE) : view_; }
  bool tiled() const { return tiled_; }
  gfx::ITextureView* map() const { return view_; }  // what the march's program reads, null: nothing to read
  gfx::IBuffer* constants() const { return constants_; }
  bool asked() const { return asked_; }
  uint32_t made() const { return made_count_; }  // how often it was made, for the tests

 private:
  bool Pipeline();
  bool TilePipelines();
  struct Bounds {  // what a map is good for
    int x = 0, z = 0;                       // its middle cell
    float cover[2] = {}, rain = 0, deck = 0;  // the cover set, most and least; the least levels
    float rise[2] = {}, depth = 0, kind = 0;  // the shape's height at the base, least and most; the layer's depth and kind
    float storm[4] = {};                      // the storm's square
  };
  gfx::IRenderDevice* device_ = nullptr;
  std::vector<uint8_t> field_, finer_, foot_;
  gfx::RefCntAutoPtr<gfx::ITexture> field_tex_, finer_tex_, foot_tex_, map_;
  gfx::RefCntAutoPtr<gfx::IBuffer> constants_;
  gfx::RefCntAutoPtr<gfx::IPipelineState> pipeline_, wide_pipeline_, tile_pipeline_;
  gfx::RefCntAutoPtr<gfx::IShaderResourceBinding> things_, wide_things_, tile_things_;
  gfx::RefCntAutoPtr<gfx::ITexture> wide_, tiles_;
  uint32_t tiles_w_ = 0, tiles_h_ = 0;
  bool wide_made_ = false, tiled_ = false, tiles_failed_ = false;
  gfx::ITextureView* view_ = nullptr;
  Bounds good_for_;
  bool there_ = false, asked_ = false, failed_ = false;
  uint32_t made_count_ = 0;
};

}  // namespace bf::render::weather
