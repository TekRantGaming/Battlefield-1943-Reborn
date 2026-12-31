// The ground's shaders and what NativeXRenderer 0.4.8.7 does with them (task T-0245, N18 of docs/move-0487.md).
//
// - D241: the pixel shaders that draw the ground (ground_shaders.inc, from NativeXRenderer's bf_ground.inc by
//   tools/ground_list.py), and two of the terrain's tyre track pass (D243) that count as a patch's.
// - D263: a depth partition's opaque ground draws reach a sliver past its inner bounds, so the near, middle and far
//   partitions overlap and leave no seam (native_partition_overlap, 0.005). Its rule is partition_overlap below.
// - D264: the ground's pixel shaders fetch textures in branches; translated with SetQuadPredication their predicated
//   code runs for the whole 2x2 quad and each pixel keeps its own results, as the console masks it. Which shaders:
//   quad_predication below. The translator configuration of the prepared shaders carries it (translator_config.h).
//
// The rules are NativeXRenderer's draw.cpp (GroundKind, QuadPredication, PartitionOverlap, TerrainHeightBinding and
// the terrain_overlap of DrawInternal), read in the 0.4.8.7 copy. Plain C++20, header only, so the setup tool of the
// prepared shaders can use it too.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>

#include "lifted_ground.h"

namespace bf::render::draw {

struct GroundShader {
  uint64_t hash;
  uint8_t kind;  // 1 the terrain's, 2 a ground patch's
};

inline constexpr GroundShader kGroundShaders[] = {
#include "ground_shaders.inc"
};

// NativeXRenderer's GroundKind (D241, D243): 0 not the ground's; 1 the terrain's; 2 a ground patch's, or the
// terrain's tyre track pass (0365AC9437C0240E and 0A7847F161DA00A7), which the game's own sun lights.
inline uint8_t ground_kind(uint64_t pixel_hash) {
  pixel_hash = own_program(pixel_hash);
  if (pixel_hash == 0x0365AC9437C0240Eull || pixel_hash == 0x0A7847F161DA00A7ull) return 2;
  const GroundShader* end = std::end(kGroundShaders);
  const GroundShader* it = std::lower_bound(std::begin(kGroundShaders), end, pixel_hash,
                                            [](const GroundShader& e, uint64_t h) { return e.hash < h; });
  return it != end && it->hash == pixel_hash ? it->kind : 0;
}

// Wake Island's far terrain: a pixel shader of its own, not in the list (D241), predicated as the ground's.
inline constexpr uint64_t kWakeFarTerrain = 0x0CA42FB2B62FA692ull;

// NativeXRenderer's QuadPredication (D264): whether a pixel shader is translated with SetQuadPredication. `on` is
// its switch (NXR_QUAD_PREDICATION=0 turns it off for tests; on by default).
inline bool quad_predication(uint64_t pixel_hash, bool on = true) {
  return on && (ground_kind(pixel_hash) != 0 || pixel_hash == kWakeFarTerrain);
}

// The default of native_partition_overlap (D263).
inline constexpr float kPartitionOverlap = 0.005f;

// NativeXRenderer's PartitionOverlap (D263). z: the depth range's two ends, then the NDC z scale and offset; changed
// in place for a draw that writes depth, when `k` is above 0 and the range is not empty. An end inside (0, 1) moves
// out by k times its own value over the range's length, and the NDC z is scaled to match, so a pixel's depth is as
// before. Kept in floats in NativeXRenderer's order of operations.
inline void partition_overlap(float z[4], bool depth_write, float k = kPartitionOverlap) {
  const float d = z[1] - z[0];
  if (!depth_write || !(k > 0.0f) || std::abs(d) < 1e-9f) return;
  const auto inner = [](float v) { return v > 0.0f && v < 1.0f; };
  const float ea = inner(z[0]) ? k * z[0] / std::abs(d) : 0.0f, eb = inner(z[1]) ? k * z[1] / std::abs(d) : 0.0f;
  if (ea == 0.0f && eb == 0.0f) return;
  z[0] = std::clamp(z[0] - ea * d, 0.0f, 1.0f), z[1] = std::clamp(z[1] + eb * d, 0.0f, 1.0f);
  z[2] /= 1.0f + ea + eb, z[3] = (z[3] + ea) / (1.0f + ea + eb);
}

// NativeXRenderer's TerrainHeightBinding, as a yes or no: the vertex shader reads one fetch constant only (the
// translator may bind it twice), and that fetch is a 2D texture of format k_16 or k_16_FLOAT at least 1024 texels
// wide (the terrain's heightmap). `bindings`: the texture bindings of the vertex shader (each with its
// fetch_constant, as ShaderInfo::textures); `fetch`: the 32 fetch constants of the draw, six words each.
template <typename Bindings>
bool terrain_height_binding(const Bindings& bindings, const uint32_t (&fetch)[32][6]) {
  if (bindings.empty()) return false;
  const uint32_t constant = bindings.front().fetch_constant;
  for (const auto& b : bindings) {
    if (b.fetch_constant != constant) return false;
  }
  const uint32_t(&w)[6] = fetch[constant & 31];
  const uint32_t type = w[0] & 3;          // FetchConstantType: 2 a texture
  const uint32_t format = w[1] & 0x3F;     // TextureFormat: 24 k_16, 30 k_16_FLOAT
  const uint32_t dimension = (w[5] >> 9) & 3;  // DataDimension: 1 k2DOrStacked
  const uint32_t width = w[2] & 0x1FFF;    // size_2d.width, minus 1
  return type == 2 && (format == 24 || format == 30) && dimension == 1 && width + 1 >= 1024;
}

// NativeXRenderer's terrain_overlap of DrawInternal (D263): the ground's depth writing, unblended draws, the terrain's
// (by its heightmap) and the ground patches' (by their pixel shader) overlap their partitions.
inline bool terrain_overlap(bool depth_test, bool depth_write, bool target0_blends, bool terrain_vertex,
                            bool pixel_shader, uint64_t pixel_hash) {
  return depth_test && depth_write && !target0_blends &&
         (terrain_vertex || (pixel_shader && ground_kind(pixel_hash) != 0));
}

}  // namespace bf::render::draw
