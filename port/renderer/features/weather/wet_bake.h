// Where each texel of a gun's or a vehicle's colour texture lies on its mesh, for the drops the rain leaves on it.
//
// The wet copy of a texture (Sky::WetCopy) is made in the texture's own space, so what it lays there stays on the model as
// it sways or drives. The texture alone does not say where on the mesh a texel is, which way it faces, or how large a
// centimetre is: that differs from model to model and from part to part. This bakes it from the model's own triangles as
// the game draws them, out of its vertices and indices in guest memory: for each texel the place on the mesh in metres (in
// the frame of the gun's main part, or of the vehicle) and the smooth facing there. So the drops have one size in
// centimetres on every part of every model and go on over the texture's seams.
//
// The baking is NativeXRenderer 0.4.8.12's (wet_bake.cpp, D470, D474, D482, D486, D1601; MIT, Copyright (c) 2026 Gustavo
// Garcia: LICENSE-NativeXRenderer). The render thread copies a mesh once, a worker thread bakes, and the textures are made
// from its result some frames later. Differences: an object with a worker that ends with it in place of globals, and bakes
// known by a number of the caller's. Its table of bead sizes by model is empty in 0.4.8.12 and is not here.
#pragma once

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#include "gfx/gfx.h"

namespace bf::render::weather {

class WetBake {
 public:
  // A vehicle's controls, kept clear of drops: a bit for each part, and a box in the frame of one part.
  struct Clear {
    uint64_t parts = 0;
    uint32_t box_part = ~0u;
    float box[6] = {};  // its least and its most corner
  };
  // A draw of the mesh. The pointers are read during the call alone.
  struct Draw {
    const uint8_t* vertices = nullptr;  // as guest memory has them, big endian
    uint32_t vertex_bytes = 0, stride = 0;
    int position = -1, uv = -1, bone = -1;  // byte offsets in a vertex, -1: none
    bool position_half = false;             // the place in four halves, else in floats
    bool uv_32 = false;                     // the texture's place in two floats, else in two halves
    uint32_t vertex_address = 0, index_address = 0;
    const uint8_t* indices = nullptr;       // big endian, null: not indexed
    uint32_t index_count = 0;
    bool index_32 = false;
    uint32_t primitive = 0;                 // the guest's: 4 a triangle list, 6 a strip; others are not baked
    const float* constants = nullptr;       // the vertex shader's 256 vec4: a gun's bones are in them
    bool weapon = false;                    // the first person weapon, else a vehicle
    uint32_t world_register = ~0u;          // the first of the three rows of a vehicle's matrix
    Clear clear;
  };

  WetBake();
  WetBake(const WetBake&) = delete;
  WetBake& operator=(const WetBake&) = delete;
  ~WetBake();

  // Adds a draw's triangles to the bake `id`, once for each mesh, and takes the world's down in its frame.
  void feed(uint64_t id, const Draw& draw);

  struct Baked {
    gfx::ITextureView* place = nullptr;   // RGBA32F: metres, w 1 where a triangle covers the texel
    gfx::ITextureView* facing = nullptr;  // RGBA32F: w 1, or 2 on the controls
    float down[3] = {0.0f, -1.0f, 0.0f};
    float uv_per_metre = 0.0f;            // of the texture's coordinates, the mean over the mesh
    uint32_t version = 0;                 // another one when the maps were made anew
  };
  // False while there is none yet.
  bool get(gfx::IRenderDevice& device, uint64_t id, Baked& out);
  void forget(uint64_t id);
  // Ends the worker and lets everything go.
  void release();

 private:
  // Both of a place's fields, kSize x kSize x 4.
  struct Fields {
    std::vector<float> place, facing;
    double density = 0.0, area = 0.0;  // the coordinates a metre, by the triangles' areas
  };
  struct Work;   // a bake as the worker has it
  struct Job;    // a mesh to bake, with its own copies of what the draw read
  struct Bake;
  void work();
  void bake(Job& job);
  void hand_over(Work& work, bool last);

  std::mutex lock_;  // guards everything below but the worker's own part of a Work
  std::condition_variable wake_;
  std::unordered_map<uint64_t, std::unique_ptr<Bake>> bakes_;
  std::deque<std::unique_ptr<Job>> jobs_;
  std::thread worker_;
  bool stop_ = false;
};

}  // namespace bf::render::weather
