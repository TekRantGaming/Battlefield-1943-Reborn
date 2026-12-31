// SPDX-License-Identifier: MIT OR Apache-2.0
// From NativeXRenderer christmas_models.h of 1943 Reborn 0.4.8.12 (MIT, LICENSE-NativeXRenderer beside
// this file), moved to our own GPU layer.
// NativeXRenderer - D417: the Christmas event's models (glb.h's .glb files) drawn into the scene.
//
// The models are files in the game's data/christmas folder (next to the executable), read on a thread of their own the
// first time a piece asks for one by name (Find), which also puts them into the card's memory: every corner of their
// triangles, and their textures with mips made here (base colour and emissive as sRGB, metallic-roughness and normals as
// they are).
//
// Each frame the pieces of the event add their instances (Add: a model, where it stands as three rows of a world
// matrix, a tint); Draw draws them all at the AO's moment (where the decorations are drawn, christmas.h), once per
// depth partition of the terrain's draws, into the scene's colour and depth, lit as the decorations are (the sky's sun
// and ambient, SkyLightUnderClouds) with the glTF material's base colour, normal map, metal and roughness, and its
// emissive light (no light source). Nothing of this runs while the event is off.
#pragma once
#include "common.h"
#include "in_view.h"

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace bf::render::event {

// What a model's instance does to its colours (ChristmasModels::Add's `mode`).
enum XmasTint : uint8_t {
  kTintMultiply = 0,  // the base colour times the tint
  kTintRedTo = 1,     // the material's reds (the hat's cloth) turned to the tint's colour, its whites kept
};

class ChristmasModels {
 public:
  ~ChristmasModels();
  // Before all else, with a device that lives to the program's end: what Draw into `scene` will ask for.
  void Ahead(gfx::IRenderDevice* device, const Into& scene, Recipes& recipes);
  // The model of that file name in data/christmas (e.g. "gift_box.glb"): its index. The first time a thread begins to
  // read it and to put it into the card's memory. Ready once that is done; one that cannot be read never is.
  int Find(const char* name);
  bool Ready(int model) const;
  // An instance for this frame's draw, of a model that is Ready: `rows` the world matrix's three rows (world = rows x
  // [x y z 1], the model's metres into the level's), `tint` rgb with its `mode` (XmasTint), `glow` added to its
  // emissive light.
  void Add(int model, const float rows[12], const float tint[3] = nullptr, uint8_t mode = kTintMultiply, float glow = 0.0f);
  size_t Count() const { return instances_.size(); }
  uint64_t drawn() const { return drawn_; }  // instances since the start, of every partition
  // This frame's instances into the scene (the AO's moment); cleared after. True if any was drawn.
  bool Draw(gfx::IRenderDevice* device, gfx::IDeviceContext* context, const TerrainFrame& terrain, double hour,
            float weather, float noon_azimuth, gfx::ITextureView* color_rtv, gfx::ITextureView* depth_dsv);
  void Clear() { instances_.clear(); }

 private:
  struct Part {
    uint32_t first_index, index_count, base_vertex;
    float base[4], emissive[4], pbr[4], flags[4];
    int textures[4];  // base, metal-rough, normal, emissive (in Model::textures; -1: the plain one)
  };
  struct Model {
    std::string name;
    std::atomic<bool> there{false};  // set by the thread that reads it, after all below
    float min[3] = {}, max[3] = {};
    std::vector<Part> parts;
    gfx::RefCntAutoPtr<gfx::IBuffer> vertices;  // every triangle corner by itself, 8 floats
    std::vector<gfx::RefCntAutoPtr<gfx::ITexture>> textures;
  };
  struct Instance {
    int model;
    float data[16];  // rows 0 to 2, then tint rgb and mode + glow * 4 (Shader: g_i)
    Box box;         // where it stands, once its model is there
  };
  // Neighbours of one model that a partition's camera can show: so many of `shown_` from `first` on.
  struct Run {
    uint32_t partition, model, first, count;
  };
  struct Pass {
    gfx::RefCntAutoPtr<gfx::IPipelineState> pso;
    gfx::RefCntAutoPtr<gfx::IShaderResourceBinding> srb;
  };
  bool Start(gfx::IRenderDevice* device);
  static void Read(gfx::IRenderDevice* device, Model& model);
  void Describe(const Into& into, const Described& use);
  Pass* GetPass(const Into& into);

  std::vector<std::unique_ptr<Model>> models_;
  std::vector<Instance> instances_;
  std::vector<uint32_t> shown_;  // instances, one partition's after the other
  std::vector<Run> runs_;
  uint64_t drawn_ = 0;
  bool tried_ = false, ready_ = false;
  gfx::IRenderDevice* device_ = nullptr;
  gfx::RefCntAutoPtr<gfx::IShader> vs_, ps_;
  gfx::RefCntAutoPtr<gfx::IBuffer> frame_constants_, part_constants_, instance_buffer_;
  uint32_t instance_capacity_ = 0;
  gfx::RefCntAutoPtr<gfx::ITexture> white_, flat_normal_, black_;
  std::map<Into, Pass> passes_;
};

// The one the event's pieces share (renderer.cpp draws it).
ChristmasModels& XmasModels();

}  // namespace bf::render::event
