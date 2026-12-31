// The SDK's analysis of a shader as our record, on SDK 0.12 (task T-0253). Only for the two tools that have the SDK's
// translator as the reference: shader_setup.cpp and both_translators.cpp. The draw reads the records through
// prepared_set.h and never includes this file.
//
// SDK 0.12 moved Shader to rex::gpu and gave its accessors new names (GetConstantRegisterMap for
// constant_register_map, and so on). The fields are the same, read in src/gpu/xenos/pipeline/shader/shader.h of both
// SDK copies.

#pragma once

#include "gpu/xenos/pipeline/shader/shader.h"

#include <algorithm>
#include <iterator>

#include "../analysis.h"

namespace bf_shaders {

// The record of an analyzed shader (Shader::IsUcodeAnalyzed).
inline ShaderAnalysis AnalysisOf(const rex::gpu::Shader& shader) {
  ShaderAnalysis a;
  const rex::gpu::Shader::ConstantRegisterMap& map = shader.GetConstantRegisterMap();
  std::copy(std::begin(map.float_bitmap), std::end(map.float_bitmap), a.float_bitmap);
  a.loop_bitmap = map.loop_bitmap;
  std::copy(std::begin(map.bool_bitmap), std::end(map.bool_bitmap), a.bool_bitmap);
  std::copy(std::begin(map.vertex_fetch_bitmap), std::end(map.vertex_fetch_bitmap), a.vertex_fetch_bitmap);
  a.float_count = map.float_count;
  a.float_dynamic_addressing = map.float_dynamic_addressing;
  a.register_static_address_bound = shader.GetRegisterStaticAddressBound();
  a.uses_register_dynamic_addressing = shader.HasRegisterDynamicAddressing();
  a.writes_interpolators = shader.GetWritesInterpolators();
  a.writes_point_size_edge_flag_kill_vertex = shader.GetWritesPointSizeEdgeFlagKillVertex();
  a.writes_color_targets = shader.GetWritesColorTargets();
  a.kills_pixels = shader.DoesKillPixels();
  a.writes_depth = shader.IsDepthWritten();
  a.uses_texture_fetch_instruction_results = shader.HasTextureFetchInstructionResults();
  a.memexport_eM_written = shader.GetMemExportEMWritten();
  return a;
}

}  // namespace bf_shaders
