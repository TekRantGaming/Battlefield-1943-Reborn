// NativeXRenderer - D470: the mesh's own frame in a weapon's or a vehicle's texture space, for the weather on its
// surface (WeatherSphere's wet copy, lib/sky/wet.glsl's SurfaceWeather layers).
//
// The wet copy of a colour texture (Sky::WetCopy) is made in the texture's own space, so what it lays there stays on
// the model as it sways or drives. The texture alone does not say where on the mesh a texel is, which way it faces or
// which way is down across it, and its UVs differ from model to model (their density, atlases, mirrored or stretched
// islands), so beads laid in them came out of different sizes and turned from part to part. This bakes, from the
// model's own triangles as the game draws them (its vertices and indices in the game's memory), for each texel the
// place on the mesh it shows (metres, in the mesh's frame: the weapon's main part's or a vehicle's model's) and the
// mesh's smooth facing there. The shader lays the beads and runs by that place (triplanar, as the walls' are by the
// world's), so they are the same size in centimetres on every part and model, round on any UVs, and unbroken across
// the texture's seams. The renderer passes the world's down in the mesh's frame each time it makes the copy. A model
// whose vertices are not 32-bit float positions with 16- or 32-bit float texture coordinates is not baked: its copy is
// then only darker and wet (no beads or runs).

#pragma once

#include <cstdint>

#include "RefCntAutoPtr.hpp"
#include "RenderDevice.h"
#include "Texture.h"
#include "TextureView.h"

namespace native_x_renderer {

// D482: a vehicle's controls by its parts (NightModelLamps's clear_parts, box_part, clear_box): its texels there get
// no beads or runs. Chosen by the model's part, never by the eye's distance.
struct WetModelClear {
  uint64_t parts = 0;
  uint32_t box_part = ~0u;
  float box[6] = {};
};

struct WetBakeDraw {
  Diligent::ITextureView* texture = nullptr;  // the original texture the draw's wet copy stands in for
  const uint8_t* vertices = nullptr;          // the vertex buffer in the game's memory (big endian words)
  uint32_t vertex_bytes = 0, stride_bytes = 0;
  int position = -1, uv = -1, bone = -1;      // byte offsets in a vertex (-1: none)
  bool uv_32 = false;                         // the texture coordinates two 32-bit floats (else two halves)
  bool position_half = false;                 // D486: the place four halves (the landing boat, the planes), else floats
  uint32_t vertex_address = 0, index_address = 0;
  const uint8_t* indices = nullptr;           // big endian; null: not indexed
  uint32_t index_count = 0;
  bool index_32 = false;
  uint32_t primitive = 0;                     // the Xenos primitive type (4 a triangle list, 6 a strip)
  const float* vs_constants = nullptr;        // c0 to c255: the weapon's bones (c[17 + step x bone], step c255.x)
  bool weapon = false;                        // the first person weapon (its bones), else a vehicle (its model's frame)
  uint32_t world_register = ~0u;              // a vehicle's world matrix's first register (three rows; ~0: upright)
  bool sized = true;                          // D474: the item's size factor from the table (else 1)
  const WetModelClear* clear = nullptr;       // D482: a vehicle's controls (null: none)
};

// Adds the draw's triangles to its texture's bake (once a mesh), and keeps the world's down in its frame. Any thread.
void WetBakeFeed(const WetBakeDraw& draw);

// The bake of `texture` for its wet copy: two RGBA32F views (meshA: the place, w 1 where a triangle covers; meshB: the
// facing), the world's down in the mesh's frame, the texture's coordinates (0 to 1) a metre of the mesh (on average:
// for the log). False: none (yet).
bool WetBakeGet(Diligent::IRenderDevice* device, Diligent::ITextureView* texture, Diligent::ITextureView** a,
                Diligent::ITextureView** b, float down[3], float* uv_per_metre, float eye_mesh[4] = nullptr);

// D482: the eye in the world now (for a vehicle drawn round it: the eye in its mesh's frame, its controls near it).
void WetBakeSetEye(const float eye[3]);

// Forgets every bake (a new level).
void WetBakeClear();

}  // namespace native_x_renderer
