// SPDX-License-Identifier: MIT OR Apache-2.0
// From NativeXRenderer christmas_hats.cpp of 1943 Reborn 0.4.8.12 (D421, D427; MIT, LICENSE-NativeXRenderer beside
// this file), on our own draw hook (recolour.h tells it the draws).
//
// Where the soldiers' heads are, from their own vertices: for the presents a runner carries in Present Run, and for
// Santa's hats (native_x_renderer_christmas_hats, off by default as in the original).
#pragma once

#include <cstdint>

#include "common.h"

namespace bf::render::event {

class ChristmasModels;

enum : uint8_t { kHeadUS = 1, kHeadJP, kKitUS, kKitJP };

// A head's or a kit's draw.
struct HeadDraw {
  const float* constants = nullptr;    // the vertex shader's 256 vec4
  const uint8_t* vertices = nullptr;   // as guest memory has them
  uint32_t stride = 0, vertex_count = 0;
  int position = -1, bone = -1, weight = -1;  // byte offsets
  bool position_half = false;                 // four half floats, else three floats
  const uint8_t* indices = nullptr;    // null: the vertices in their order
  uint32_t index_count = 0, index_offset = 0;
  bool index_32 = false;
  const gfx::Viewport* viewport = nullptr;
  const gfx::Rect* scissor = nullptr;
  const float* ndc_scale = nullptr;
  const float* ndc_offset = nullptr;
  uint8_t depth_func = 0;
};

// Where a vertex shader with bones has a vertex's position, bones and weights; false for another shader.
bool HeadLayout(uint64_t vertex_hash, HeadDraw& out);

bool ChristmasHatsOn();
// The heads are read while the hats are on or Present Run has a carrier.
bool ChristmasHeadsWanted();
void ChristmasWantHeads();
// The head drawn nearest `at` within `reach` metres (level): its top and the way the face looks.
bool ChristmasHeadNear(const float at[3], float reach, float top[3], float front[2]);

void ChristmasHatOnHead(const HeadDraw& d, uint8_t kind, uint64_t frame);
// This frame's hats, and the cameras of the depth partitions the heads were drawn in that `t` lacks.
void ChristmasHatsAdd(ChristmasModels& models, uint64_t frame);
void ChristmasHatCameras(TerrainFrame& t, uint64_t frame);

}  // namespace bf::render::event
