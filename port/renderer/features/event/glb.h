// SPDX-License-Identifier: MIT OR Apache-2.0
// From NativeXRenderer glb.h of 1943 Reborn 0.4.8.12 (MIT, LICENSE-NativeXRenderer beside
// this file), moved to our own GPU layer.
// NativeXRenderer - D417: a glTF 2.0 binary (.glb) model reader, for the Christmas event's models (christmas_models.h).
//
// What it takes: one .glb (a JSON chunk and a binary chunk; no outside files or data URIs), its default scene's nodes
// with their transforms (matrix, or translation, rotation and scale), each mesh's triangle primitives (triangles,
// strips and fans; indexed or not) with POSITION, NORMAL and TEXCOORD_0 (float, or normalized bytes and shorts), and
// each primitive's material: the metallic-roughness model's base colour (factor and texture), its metallic-roughness
// texture, the normal texture, the emissive factor and texture, and alpha mode MASK's cut-off. The textures' images are
// PNG or JPEG in the binary chunk, decoded here (stb_image) to RGBA8.
//
// What it leaves: animations, morph targets, cameras, lights, sparse accessors, texture transforms and other
// extensions. A skinned mesh is taken at its rest pose (its node's transform, the joints not applied): the hats have no
// need of their bones. Everything comes out in the model's own space (the glTF's: metres, y up, the front +z).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace bf::render::event {

struct GlbImage {
  uint32_t width = 0, height = 0;
  std::vector<uint8_t> rgba;  // width * height * 4
};

struct GlbPart {
  // Each vertex 8 floats: position xyz, normal xyz (zero when the model has none: made flat by the triangles), uv.
  std::vector<float> vertices;
  std::vector<uint32_t> indices;  // triangles
  float base[4] = {1, 1, 1, 1};
  float emissive[3] = {0, 0, 0};
  float metallic = 1.0f, roughness = 1.0f;
  float alpha_cutoff = -1.0f;  // MASK's cut-off; -1: opaque (OPAQUE and BLEND both drawn opaque)
  float normal_scale = 1.0f;
  int base_image = -1, metal_rough_image = -1, normal_image = -1, emissive_image = -1;  // in GlbModel::images
  bool double_sided = false;
};

struct GlbModel {
  std::vector<GlbPart> parts;
  std::vector<GlbImage> images;
  float min[3] = {0, 0, 0}, max[3] = {0, 0, 0};  // the bounds of every part's positions
  uint32_t triangles = 0;
};

// Reads a .glb's bytes into `out`. False (with a reason in `error`) when it is not one this reader takes.
bool ReadGlb(const uint8_t* data, size_t size, GlbModel& out, std::string* error);

}  // namespace bf::render::event
