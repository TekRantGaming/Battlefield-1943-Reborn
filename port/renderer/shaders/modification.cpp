// The translator modification of a draw from the analysis records (task T-0169): see modification.h.

#include "modification.h"

#include <algorithm>

namespace bf_shaders {

namespace {

constexpr uint32_t kMaxInterpolators = 16;
// xenos::PrimitiveType::kPointList.
constexpr uint32_t kPrimitivePointList = 1;
// xenos::EdramMode::kColorDepth.
constexpr uint32_t kEdramColorDepth = 4;
// xenos::CompareFunction::kAlways.
constexpr uint32_t kCompareAlways = 7;
// SpirvShaderTranslator::Modification::DepthStencilMode.
constexpr uint64_t kDepthStencilNoModifiers = 0, kDepthStencilEarlyHint = 1;

constexpr uint32_t Bits(uint32_t value, uint32_t shift, uint32_t count) {
  return (value >> shift) & ((uint32_t(1) << count) - 1);
}

// Fields of the registers (registers.h).
uint32_t VsNumReg(uint32_t sq_program_cntl) { return Bits(sq_program_cntl, 0, 6); }
uint32_t PsNumReg(uint32_t sq_program_cntl) { return Bits(sq_program_cntl, 8, 6); }
bool ParamGen(uint32_t sq_program_cntl) { return Bits(sq_program_cntl, 18, 1) != 0; }
uint32_t SampleControl(uint32_t sq_context_misc) { return Bits(sq_context_misc, 2, 2); }
uint32_t ParamGenPos(uint32_t sq_context_misc) { return Bits(sq_context_misc, 8, 8); }
uint32_t SamplingPattern(uint32_t sq_interpolator_cntl) { return Bits(sq_interpolator_cntl, 16, 16); }
uint32_t PsUcpMode(uint32_t pa_cl_clip_cntl) { return Bits(pa_cl_clip_cntl, 14, 2); }
uint32_t PrimitiveType(uint32_t vgt_draw_initiator) { return Bits(vgt_draw_initiator, 0, 6); }
uint32_t EdramMode(uint32_t rb_modecontrol) { return Bits(rb_modecontrol, 0, 3); }
uint32_t MsaaSamples(uint32_t rb_surface_info) { return Bits(rb_surface_info, 16, 2); }
uint32_t ColorFormat(uint32_t rb_color_info) { return Bits(rb_color_info, 16, 4); }

// draw_util::DoesCoverageDependOnAlpha.
bool CoverageDependsOnAlpha(uint32_t rb_colorcontrol) {
  const uint32_t alpha_func = Bits(rb_colorcontrol, 0, 3);
  const bool alpha_test = Bits(rb_colorcontrol, 3, 1) != 0;
  const bool alpha_to_mask = Bits(rb_colorcontrol, 4, 1) != 0;
  return (alpha_test && alpha_func != kCompareAlways) || alpha_to_mask;
}

// xenos::GetColorRenderTargetFormatComponentCount. The SDK asserts on the formats that are not color target
// formats and gives 0, as here.
uint32_t ColorFormatComponents(uint32_t format) {
  switch (format) {
    case 0:   // k_8_8_8_8
    case 1:   // k_8_8_8_8_GAMMA
    case 2:   // k_2_10_10_10
    case 3:   // k_2_10_10_10_FLOAT
    case 5:   // k_16_16_16_16
    case 7:   // k_16_16_16_16_FLOAT
    case 10:  // k_2_10_10_10_AS_10_10_10_10
    case 12:  // k_2_10_10_10_FLOAT_AS_16_16_16_16
      return 4;
    case 4:   // k_16_16
    case 6:   // k_16_16_FLOAT
    case 15:  // k_32_32_FLOAT
      return 2;
    case 14:  // k_32_FLOAT
      return 1;
    default:
      return 0;
  }
}

// xenos::GetInterpolatorSamplingPattern: a bit per interpolator, 1 at the centre, 0 at the centroid.
uint32_t InterpolatorSamplingPattern(uint32_t msaa_samples, uint32_t sample_control, uint32_t pattern) {
  constexpr uint32_t kAll = (uint32_t(1) << kMaxInterpolators) - 1;
  if (msaa_samples == 0 || sample_control == 1) return kAll;  // 1X, or kCentersOnly: every one at the centre
  if (sample_control == 0) return 0;                          // kCentroidsOnly
  return pattern;                                             // kCentroidsAndCenters
}

uint64_t Field(uint64_t value, uint32_t shift, uint32_t count) {
  return (value & ((uint64_t(1) << count) - 1)) << shift;
}

}  // namespace

uint32_t DynamicAddressableRegisterCount(const ShaderAnalysis& shader, uint32_t program_cntl_num_reg) {
  if (!shader.uses_register_dynamic_addressing) return 0;
  return std::max(program_cntl_num_reg + uint32_t(1), shader.register_static_address_bound);
}

uint32_t InterpolatorInputMask(const ShaderAnalysis& pixel, uint32_t sq_program_cntl, uint32_t sq_context_misc,
                               uint32_t& param_gen_position) {
  const uint32_t count =
      std::min(kMaxInterpolators, std::max(pixel.register_static_address_bound,
                                           DynamicAddressableRegisterCount(pixel, PsNumReg(sq_program_cntl))));
  uint32_t mask = (uint32_t(1) << count) - 1;
  const uint32_t position = ParamGenPos(sq_context_misc);
  if (ParamGen(sq_program_cntl) && position < count) {
    mask &= ~(uint32_t(1) << position);  // PsParamGen writes it
    param_gen_position = position;
  } else {
    param_gen_position = UINT32_MAX;
  }
  return mask;
}

bool PixelShaderNeeded(const ShaderAnalysis& pixel, const DrawRegisters& regs) {
  if (EdramMode(regs.rb_modecontrol) != kEdramColorDepth) return false;
  if (pixel.kills_pixels || pixel.writes_depth || pixel.memexport_eM_written ||
      (pixel.writes_color_target(0) && CoverageDependsOnAlpha(regs.rb_colorcontrol))) {
    return true;
  }
  for (uint32_t rt = 0; rt < 4; ++rt) {
    if (!pixel.writes_color_target(rt)) continue;
    const uint32_t components = ColorFormatComponents(ColorFormat(regs.rb_color_info[rt]));
    if ((regs.rb_color_mask >> (rt * 4)) & ((uint32_t(1) << components) - 1)) return true;
  }
  return false;  // only depth and stencil pass through
}

DrawModifications ChooseModifications(const ShaderAnalysis& vertex, const ShaderAnalysis* pixel,
                                      const DrawInputs& draw) {
  const DrawRegisters& regs = draw.regs;
  DrawModifications out;
  // DrawInternal: a pixel program counts only in the color and depth mode, and only when it is needed.
  out.pixel_shader_used =
      pixel && EdramMode(regs.rb_modecontrol) == kEdramColorDepth && PixelShaderNeeded(*pixel, regs);
  if (out.pixel_shader_used) {
    out.interpolator_mask = vertex.writes_interpolators &
                            InterpolatorInputMask(*pixel, regs.sq_program_cntl, regs.sq_context_misc,
                                                  out.param_gen_position);
  }
  const uint32_t primitive = PrimitiveType(regs.vgt_draw_initiator);

  // The vertex shader: user clip planes, vertex kill with "and" and tessellation are 0 on this device.
  uint32_t output_point_parameters;
  if (draw.host_vertex_shader_type == kHostPointListAsTriangleStrip) {
    output_point_parameters = out.param_gen_position != UINT32_MAX;
  } else {
    output_point_parameters =
        (vertex.writes_point_size_edge_flag_kill_vertex & 0b001) && primitive == kPrimitivePointList;
  }
  out.vertex = Field(out.interpolator_mask, 0, 16) | Field(output_point_parameters, 16, 1) |
               Field(DynamicAddressableRegisterCount(vertex, VsNumReg(regs.sq_program_cntl)), 17, 8) |
               Field(PsUcpMode(regs.pa_cl_clip_cntl), 30, 2) | Field(draw.host_vertex_shader_type, 32, 4) |
               (draw.nan_clip && NanClipCovers(draw.host_vertex_shader_type) ? kVertexNanClip : 0);

  if (!out.pixel_shader_used) return out;
  const uint32_t centroid =
      out.interpolator_mask & ~InterpolatorSamplingPattern(MsaaSamples(regs.rb_surface_info),
                                                           SampleControl(regs.sq_context_misc),
                                                           SamplingPattern(regs.sq_interpolator_cntl));
  uint64_t value = Field(out.interpolator_mask, 0, 16) | Field(centroid, 16, 16) |
                   Field(DynamicAddressableRegisterCount(*pixel, PsNumReg(regs.sq_program_cntl)), 32, 8);
  if (out.param_gen_position < kMaxInterpolators) {
    value |= Field(1, 40, 1) | Field(out.param_gen_position, 41, 4) |
             Field(primitive == kPrimitivePointList, 45, 1) | Field(draw.param_gen_texel_centre, 49, 1) |
             Field(draw.target_reduced, 50, 1);
  }
  const bool early = pixel->implicit_early_z_write_allowed() &&
                     (!pixel->writes_color_target(0) || !CoverageDependsOnAlpha(regs.rb_colorcontrol));
  value |= Field(early ? kDepthStencilEarlyHint : kDepthStencilNoModifiers, 46, 3);
  out.pixel = value;
  return out;
}

}  // namespace bf_shaders
