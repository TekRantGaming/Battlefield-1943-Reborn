// NativeXRenderer - D417: the Christmas event's models (glb.h's .glb files) drawn into the scene.
//
// The models are files in the game's data/christmas folder (next to the executable), read on a thread of their own the
// first time a piece asks for one by name (Find), uploaded at the next draw: their parts' vertices and indices, and
// their textures with mips made here (base colour and emissive as sRGB, metallic-roughness and normals as they are).
//
// Each frame the pieces of the event add their instances (Add: a model, where it stands as three rows of a world
// matrix, a tint); Draw draws them all at the AO's moment (where the decorations are drawn, christmas.h), once per
// depth partition of the terrain's draws, into the scene's colour and depth, lit as the decorations are (the sky's sun
// and ambient, SkyLightUnderClouds) with the glTF material's base colour, normal map, metal and roughness, and its
// emissive light (no light source). Nothing of this runs while the event is off.
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <tuple>
#include <vector>

#include "Buffer.h"
#include "DeviceContext.h"
#include "PipelineState.h"
#include "RefCntAutoPtr.hpp"
#include "RenderDevice.h"
#include "Sampler.h"
#include "ShaderResourceBinding.h"
#include "Texture.h"
#include "TextureView.h"

namespace native_x_renderer {

struct GlbModel;
struct TerrainFrame;

// What a model's instance does to its colours (ChristmasModels::Add's `mode`).
enum XmasTint : uint8_t {
  kTintMultiply = 0,  // the base colour times the tint
  kTintRedTo = 1,     // the material's reds (the hat's cloth) turned to the tint's colour, its whites kept
};

class ChristmasModels {
 public:
  ~ChristmasModels();
  // The model of that file name in data/christmas (e.g. "gift_box.glb"): its index, read the first time (on a thread);
  // -1 if it cannot be read. Its instances are drawn once it is loaded (Ready).
  int Find(const char* name);
  bool Ready(int model) const;
  // The model's bounds in its own space (glb.h), once loaded; false before.
  bool Bounds(int model, float min[3], float max[3]) const;
  // An instance for this frame's draw: `rows` the world matrix's three rows (world = rows x [x y z 1], the model's
  // metres into the level's), `tint` rgb with its `mode` (XmasTint), `glow` added to its emissive light.
  void Add(int model, const float rows[12], const float tint[3] = nullptr, uint8_t mode = kTintMultiply, float glow = 0.0f);
  size_t Count() const { return instances_.size(); }
  // This frame's instances into the scene (the AO's moment); cleared after. True if any was drawn.
  bool Draw(Diligent::IRenderDevice* device, Diligent::IDeviceContext* context, const TerrainFrame& terrain, double hour,
            float weather, float noon_azimuth, Diligent::ITextureView* color_rtv, Diligent::ITextureView* depth_dsv);
  void Clear() { instances_.clear(); }

 private:
  struct Part {
    uint32_t first_index, index_count, base_vertex;
    float base[4], emissive[4], pbr[4], flags[4];
    int textures[4];  // base, metal-rough, normal, emissive (in Model::textures; -1: the plain one)
    bool double_sided;
  };
  struct Model {
    std::string name;
    std::shared_ptr<GlbModel> loaded;  // set by the reading thread; taken at the upload
    bool failed = false, uploaded = false;
    float min[3] = {}, max[3] = {};
    std::vector<Part> parts;
    Diligent::RefCntAutoPtr<Diligent::IBuffer> vertices, indices;
    std::vector<Diligent::RefCntAutoPtr<Diligent::ITexture>> textures;
  };
  struct Instance {
    int model;
    float data[16];  // rows 0 to 2, then tint rgb and mode + glow * 4 (Shader: g_i)
  };
  struct Pass {
    Diligent::RefCntAutoPtr<Diligent::IPipelineState> pso;
    Diligent::RefCntAutoPtr<Diligent::IShaderResourceBinding> srb;
  };
  bool Start(Diligent::IRenderDevice* device);
  bool Upload(Diligent::IRenderDevice* device, Diligent::IDeviceContext* context, Model& model);
  Pass* GetPass(Diligent::TEXTURE_FORMAT color, Diligent::TEXTURE_FORMAT depth, uint8_t depth_func, uint32_t samples,
                bool double_sided);

  mutable std::mutex mutex_;  // models_' `loaded` and `failed` (the reading threads)
  std::vector<std::unique_ptr<Model>> models_;
  std::vector<Instance> instances_;
  bool tried_ = false, ready_ = false;
  Diligent::IRenderDevice* device_ = nullptr;
  Diligent::RefCntAutoPtr<Diligent::IShader> vs_, ps_;
  Diligent::RefCntAutoPtr<Diligent::IBuffer> frame_constants_, part_constants_, instance_buffer_;
  uint32_t instance_capacity_ = 0;
  Diligent::RefCntAutoPtr<Diligent::ITexture> white_, flat_normal_, black_;
  std::map<std::tuple<int, int, int, int, int>, Pass> passes_;
};

// The one the event's pieces share (renderer.cpp draws it).
ChristmasModels& XmasModels();

}  // namespace native_x_renderer
