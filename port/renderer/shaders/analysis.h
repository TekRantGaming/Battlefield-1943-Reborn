// What the SDK's shader analysis (Shader::AnalyzeUcode) finds in one shader's microcode, kept in the prepared set
// (task T-0169) so that a draw needs no ReXGlue to choose its translation and to fill its constants.
//
// One record per (shader type, microcode hash), the key of the prepared set without the modification. The fields
// are the ones a draw reads, VERIFIED by reading the SDK's shader.h and NativeXRenderer's draw.cpp:
// - the constant register map: which float, bool and loop constants and which vertex fetch constants the shader
//   reads. The translator packs the float constants tightly by the float bitmap unless the shader indexes them
//   dynamically (GetPackedFloatConstantIndex below).
// - what the modification of a draw is chosen from (modification.h): the static register bound and dynamic
//   register addressing, the interpolators and color targets written, the point size, edge flag and vertex kill
//   exports, pixel kills, depth writes, memory export.
//
// Plain C++20 with the standard library only. No ReXGlue, no NativeXRenderer.

#pragma once

#include <bit>
#include <cstdint>

namespace bf_shaders {

struct ShaderAnalysis {
  // Shader::ConstantRegisterMap.
  uint64_t float_bitmap[4] = {};        // the float constants read, from the type's base
  uint32_t loop_bitmap = 0;             // the loop constants read, 0 to 31
  uint32_t bool_bitmap[8] = {};         // the bool constants read, 0 to 255
  uint32_t vertex_fetch_bitmap[3] = {};  // the vertex fetch constants read, 0 to 95
  uint32_t float_count = 0;             // how many float constants are read
  bool float_dynamic_addressing = false;  // floats indexed dynamically: not packed, the bitmap is all ones

  // Shader fields the modification and the draw are chosen from.
  uint32_t register_static_address_bound = 0;
  bool uses_register_dynamic_addressing = false;
  uint32_t writes_interpolators = 0;                   // a bit per interpolator, 16
  uint32_t writes_point_size_edge_flag_kill_vertex = 0;  // bit 0 point size, 1 edge flag, 2 vertex kill
  uint32_t writes_color_targets = 0;                   // a bit per color target, 4
  bool kills_pixels = false;
  bool writes_depth = false;
  bool uses_texture_fetch_instruction_results = false;
  uint8_t memexport_eM_written = 0;

  bool operator==(const ShaderAnalysis&) const = default;

  // As Shader::implicit_early_z_write_allowed.
  bool implicit_early_z_write_allowed() const {
    return !kills_pixels && !writes_depth && !memexport_eM_written;
  }
  bool writes_color_target(uint32_t i) const { return (writes_color_targets >> i) & 1u; }

  // As Shader::ConstantRegisterMap::GetPackedFloatConstantIndex: the index of float constant `float_constant`
  // (0 to 255, from the type's base) in the shader's packed float constant array, or UINT32_MAX when the shader
  // does not read it.
  uint32_t GetPackedFloatConstantIndex(uint32_t float_constant) const {
    if (float_constant >= 256) return UINT32_MAX;
    if (float_dynamic_addressing) return float_constant;
    const uint32_t block = float_constant / 64, bit = float_constant % 64;
    if (!(float_bitmap[block] & (uint64_t(1) << bit))) return UINT32_MAX;
    uint32_t offset = 0;
    for (uint32_t i = 0; i < block; ++i) offset += uint32_t(std::popcount(float_bitmap[i]));
    return offset + uint32_t(std::popcount(float_bitmap[block] & ((uint64_t(1) << bit) - 1)));
  }
};

}  // namespace bf_shaders
