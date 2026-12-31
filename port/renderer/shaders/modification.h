// The translator modification of a draw, chosen from the shaders' analysis records (analysis.h) and the GPU
// registers of the draw, with no ReXGlue (task T-0169).
//
// It does what NativeXRenderer's DrawPath::DrawInternal does before it looks a translation up (draw.cpp, from
// "Shaders." to the pixel modification), which follows the SDK's VulkanPipelineCache::GetCurrent*ShaderModification
// for a device without clip and cull distances. Read in those sources and the SDK's shader.h, translator.cpp,
// draw.cpp (IsPixelShaderNeededWithRasterization), draw.h (DoesCoverageDependOnAlpha), xenos.h and registers.h.
// Until December 2026 a private build compared the result with NativeXRenderer's at every draw of its runs.
//
// The nan_clip bit depends on the device's clip distances and the set's configuration. DrawInputs::nan_clip says
// whether both have it; left off, the bit stays 0 and the draw sets it itself (draw/src/host_draw.cpp, task T-0245).
//
// Reborn 0.4.8.12: nan_clip covers point and rectangle lists too (D411, NanClipCovers), and a pixel shader that reads
// its pixel position in a view drawn smaller for an upscaler has param_gen_reduced (D802).
//
// The modification's bits, as the SDK's SpirvShaderTranslator::Modification (version 12) lays them out:
//   vertex, low word:  interpolator_mask 0..15, output_point_parameters 16, dynamic_addressable_register_count
//                      17..24, user_clip_plane_count 25..27, user_clip_plane_cull 28, vertex_kill_and 29,
//                      point_ps_ucp_mode 30..31
//   vertex, high word: host_vertex_shader_type 32..35, tessellation_mode 36..37, nan_clip 38 (SDK 0.12 of Reborn
//                      0.4.8.7; the layout is otherwise SDK 0.10's, read in spirv_translator.h of both copies)
//   pixel, low word:   interpolator_mask 0..15, interpolators_centroid 16..31
//   pixel, high word:  dynamic_addressable_register_count 32..39, param_gen_enable 40, param_gen_interpolator
//                      41..44, param_gen_point 45, depth_stencil_mode 46..48, param_gen_texel_centre 49,
//                      param_gen_reduced 50 (Reborn 0.4.8.12)
//
// Plain C++20 with the standard library only.

#pragma once

#include <cstdint>

#include "analysis.h"

namespace bf_shaders {

// Bits of the modification that the other code sets or tests by name.
inline constexpr uint64_t kVertexNanClip = uint64_t(1) << 38;
inline constexpr uint64_t kPixelParamGenEnable = uint64_t(1) << 40;
inline constexpr uint64_t kPixelParamGenTexelCentre = uint64_t(1) << 49;
inline constexpr uint64_t kPixelParamGenReduced = uint64_t(1) << 50;

// The SDK's Shader::HostVertexShaderType as this game meets it.
inline constexpr uint32_t kHostVertex = 0, kHostPointListAsTriangleStrip = 9, kHostRectangleListAsTriangleStrip = 10;

// The host vertex shader types whose bad positions are clipped (NativeXRenderer's NanClipCovers, D411), for a draw
// and for a translation in a list alike.
constexpr bool NanClipCovers(uint32_t host_vertex_shader_type) {
  return host_vertex_shader_type == kHostVertex || host_vertex_shader_type == kHostPointListAsTriangleStrip ||
         host_vertex_shader_type == kHostRectangleListAsTriangleStrip;
}

// A vertex modification of a list as this run draws it (DrawPath::StoredVertexModification, D265).
constexpr uint64_t StoredVertexModification(uint64_t modification, bool nan_clip) {
  const bool covered = NanClipCovers(uint32_t(modification >> 32) & 0xF);
  return (modification & ~kVertexNanClip) | (nan_clip && covered ? kVertexNanClip : 0);
}

// A pixel modification of a list as this run draws it (D164: the texel centre is the run's, not the list's).
constexpr uint64_t StoredPixelModification(uint64_t modification, bool texel_centre) {
  if (!(modification & kPixelParamGenEnable)) return modification;
  return (modification & ~kPixelParamGenTexelCentre) | (texel_centre ? kPixelParamGenTexelCentre : 0);
}

// The registers of a draw the choice reads, as raw values of the GPU's register file.
struct DrawRegisters {
  uint32_t sq_program_cntl = 0;       // SQ_PROGRAM_CNTL
  uint32_t sq_context_misc = 0;       // SQ_CONTEXT_MISC
  uint32_t sq_interpolator_cntl = 0;  // SQ_INTERPOLATOR_CNTL
  uint32_t pa_cl_clip_cntl = 0;       // PA_CL_CLIP_CNTL
  uint32_t vgt_draw_initiator = 0;    // VGT_DRAW_INITIATOR
  uint32_t rb_modecontrol = 0;        // RB_MODECONTROL
  uint32_t rb_surface_info = 0;       // RB_SURFACE_INFO
  uint32_t rb_colorcontrol = 0;       // RB_COLORCONTROL
  uint32_t rb_color_mask = 0;         // RB_COLOR_MASK
  uint32_t rb_color_info[4] = {};     // RB_COLOR_INFO, RB_COLOR1_INFO, RB_COLOR2_INFO, RB_COLOR3_INFO
};

// What the draw has besides the registers.
struct DrawInputs {
  DrawRegisters regs;
  // The SDK's Shader::HostVertexShaderType the primitive processor chose (0 kVertex; 4 bits).
  uint32_t host_vertex_shader_type = 0;
  // NativeXRenderer's option D164 (param_gen_texel_centre_): the pixel position of PsParamGen at the texel centre.
  bool param_gen_texel_centre = false;
  // D256: this run clips bad vertex positions. The device has clip distances, and the shaders are made for it.
  bool nan_clip = false;
  // D802: the draw's first color target is a view drawn smaller for an upscaler. The draw then fills the system
  // constant param_gen_reduced_scale_inv with 1 over that view's scale.
  bool target_reduced = false;
};

struct DrawModifications {
  bool pixel_shader_used = false;  // false: the draw has no pixel shader, pixel is 0
  uint32_t interpolator_mask = 0;
  uint32_t param_gen_position = UINT32_MAX;  // the PsParamGen interpolator, UINT32_MAX when none
  uint64_t vertex = 0;
  uint64_t pixel = 0;
};

// Shader::GetDynamicAddressableRegisterCount.
uint32_t DynamicAddressableRegisterCount(const ShaderAnalysis& shader, uint32_t program_cntl_num_reg);

// Shader::GetInterpolatorInputMask of a pixel shader.
uint32_t InterpolatorInputMask(const ShaderAnalysis& pixel, uint32_t sq_program_cntl, uint32_t sq_context_misc,
                               uint32_t& param_gen_position);

// draw_util::IsPixelShaderNeededWithRasterization, memory export included.
bool PixelShaderNeeded(const ShaderAnalysis& pixel, const DrawRegisters& regs);

// The vertex and pixel modifications of a draw. `pixel` is the record of the pixel program loaded, or nullptr when
// none is. As DrawInternal: the pixel shader is used only in the color and depth EDRAM mode and when it is needed.
DrawModifications ChooseModifications(const ShaderAnalysis& vertex, const ShaderAnalysis* pixel,
                                      const DrawInputs& draw);

}  // namespace bf_shaders
