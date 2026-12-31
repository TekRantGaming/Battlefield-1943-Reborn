// Reads the storage `<cache>/renderer/5841097E.pipelines` without changing it (task T-0043). Its format is version 2 of
// NativeXRenderer's storage.cpp. The storage is what Reborn's shader_prep.cpp writes from the shipped list and the
// player's files at the first start, and what runs met since. shader_store.h is the side that writes it.
//
// The file is a header of four words (magic "XNPS", version 2, the size of a pipeline's state, 0) and records that each
// start with a tag byte: 'S' a shader's microcode, 'T' a translation (a shader and a modification), 'P' a pipeline (two
// translations and the fixed state).

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace bf_shaders {

struct StoredShader {
  uint8_t type = 0;
  uint64_t hash = 0;
  std::vector<uint32_t> ucode;  // big endian dwords, as in guest memory
};

struct StoredTranslation {
  uint8_t type = 0;
  uint64_t hash = 0, modification = 0;
};

// The fixed state of a stored pipeline: NativeXRenderer's PipelineState (pipelines.h of Reborn 0.4.8.12), byte for byte.
// The numbers are those of DiligentCore's enums. stored_pipeline.h turns them into ours and back.
struct StoredPipelineState {
  uint64_t shaders[2];         // 0 in a file
  uint16_t color_formats[4];   // TEXTURE_FORMAT, 0 for none
  uint16_t depth_format;
  uint8_t color_count;
  uint8_t samples;             // 1, 2, 4 or 8
  uint8_t topology;            // PRIMITIVE_TOPOLOGY
  uint8_t cull_mode;           // CULL_MODE
  uint8_t front_counter_clockwise;
  uint8_t wireframe;
  uint8_t depth_clip;
  uint8_t depth_enable, depth_write, depth_compare;  // COMPARISON_FUNCTION
  uint8_t stencil_enable, stencil_read_mask, stencil_write_mask;
  uint8_t stencil_front[4];    // STENCIL_OP: fail, depth fail, pass; COMPARISON_FUNCTION
  uint8_t stencil_back[4];
  uint8_t padding[5];
  int32_t depth_bias;
  float depth_bias_slope;
  struct Target {
    uint8_t blend_enable, src, dst, op, src_alpha, dst_alpha, op_alpha, write_mask;  // BLEND_FACTOR, BLEND_OPERATION
  } targets[4];
  uint8_t tail[4];
};
static_assert(sizeof(StoredPipelineState) == 96, "the file's records have this size");

struct StoredPipeline {
  uint64_t vertex_hash, vertex_modification;
  uint64_t pixel_hash, pixel_modification;  // 0, 0: no pixel shader. A hash of all ones: a motion pipeline (D137)
  StoredPipelineState state;
};
static_assert(sizeof(StoredPipeline) == 128, "the file's records have no padding");
inline constexpr uint64_t kStoredMotionPixelHash = ~uint64_t(0);

struct StorageContents {
  std::vector<StoredShader> shaders;
  std::vector<StoredTranslation> translations;
  std::vector<StoredPipeline> pipelines;
  // How the file ended. cut_short: inside a record, as when the program was ended while it wrote. damaged: at a record
  // whose content is wrong (D407). What came before counts in both cases.
  bool cut_short = false, damaged = false;
  size_t bytes = 0, good_bytes = 0;  // the file's size, and up to where its records are whole and right
};

// False for a missing file or one of another format or version.
bool ReadStorage(const std::filesystem::path& path, StorageContents& out, std::string* error);

// The words at the start of a file that is written anew.
inline constexpr uint32_t kStorageHeader[4] = {0x53504E58, 2, sizeof(StoredPipelineState), 0};
inline constexpr uint8_t kStoredShaderTag = 'S', kStoredTranslationTag = 'T', kStoredPipelineTag = 'P';

}  // namespace bf_shaders
