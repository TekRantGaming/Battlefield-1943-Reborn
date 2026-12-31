// The pipelines of the storage in our renderer's values, and which of them a run makes before its first draw.
//
// A record of the file (StoredPipeline, storage_reader.h) names two translations and a fixed state in the numbers of
// DiligentCore's enums, since NativeXRenderer began the file. A draw of ours asks for a pipeline with a FixedState in
// Vulkan's numbers (../draw/src/pipeline_state.h). The two hold the same facts, so each turns into the other without
// loss. A record that turns into the FixedState a draw will ask with is made in time; one bit off and it is made for
// nothing, so what our state normalizes is done here too.
//
//   RunFacts run{samples, depth_unorm24, clip_distances, texel_centre, bias_dynamic};
//   RunPipelines pipelines = PipelinesFor(contents.pipelines, run);
//   for (const DrawPipeline& p : pipelines.now) ...                 // made at the start
//   store.AddPipeline(record) with ToStored(drawn, record)          // a new one of a draw, once it is made
//
// Plain C++20 with the standard library only. The Vulkan numbers are written out, so no Vulkan header is needed.
#pragma once

#include <cstdint>
#include <vector>

#include "../draw/src/pipeline_state.h"
#include "prepared_set.h"
#include "storage_reader.h"

namespace bf_shaders {

// A pipeline as a draw asks for it.
struct DrawPipeline {
  TranslationKey vertex{0, 0, 0};
  TranslationKey pixel{1, 0, 0};  // hash 0: no pixel shader
  bf::render::draw::FixedState state{};
  uint32_t formats[5] = {};  // VkFormat of the four color slots and the depth slot, 0 for none
  uint32_t topology = 0;     // VkPrimitiveTopology
  uint32_t samples = 1;
};

enum class Stored : uint8_t {
  kDraw,
  kMotion,   // D137: of a draw's object motion. `pixel` is then no shader of the game: its hash is 0
  kUnknown,  // a number or a format that no draw of this version has (a list of an older Reborn has some)
};
Stored FromStored(const StoredPipeline& stored, DrawPipeline& out);
// False when the file has no number for a format of it: it is not kept then.
bool ToStored(const DrawPipeline& pipeline, StoredPipeline& out, bool motion = false);

// What decides which records a run can use.
struct RunFacts {
  uint32_t samples = 1;         // the run's host MSAA: 1, 2 or 4
  bool depth_unorm24 = true;    // depth targets of the game's D24S8 are D24_UNORM_S8_UINT here, else D32_SFLOAT_S8_UINT
  bool clip_distances = true;   // D256, D265: vertex shaders clip bad positions in this run
  bool texel_centre = false;    // D164: pixel positions are given at the texel centre in this run
  bool bias_dynamic = false;    // a draw sets its depth bias, and a pipeline knows only whether it has one: 1 and 0, or
                                // 0 and 0. The list has the bias of each render scale its players had, 37 of them
};
// A pipeline as this run draws with it: a list may be of a run on another card. Its MSAA setting stays as it is.
void ForRun(DrawPipeline& pipeline, const RunFacts& run);

struct RunPipelines {
  std::vector<DrawPipeline> now;         // in the file's order, each once
  std::vector<DrawPipeline> other_msaa;  // D406: of the other MSAA settings, made when the setting changes in play
  std::vector<DrawPipeline> motion;      // D137: made once object motion is on
  size_t same = 0;                       // the same as one before, once this run's forms were applied
  size_t unknown = 0;
};
RunPipelines PipelinesFor(const std::vector<StoredPipeline>& stored, const RunFacts& run);

}  // namespace bf_shaders
