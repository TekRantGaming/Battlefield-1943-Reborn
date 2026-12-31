// The reference side of the test of the fixed function state (task T-0041). Built only by run.py, with the SDK's
// own util/draw.cpp and registers.cpp from local/ (never committed). DiligentCore's values come from
// diligent_view.h, which run.py checks against DiligentCore's own headers in local/.
//
// What is compiled from the SDK: the register layouts, IsPrimitivePolygonal, IsRasterizationPotentiallyDone,
// GetNormalizedDepthControl, GetNormalizedColorMask, GetPreferredFacePolygonOffset, GetD3D10IntegerPolygonOffset,
// GetScissor and GetHostViewportInfo. What is written here from reading: NativeXRenderer's use of them in DrawPath::DrawInternal (draw.cpp,
// "Render targets" to the alpha to coverage blend) and in PipelineCache::Get (pipelines.cpp), filling DiligentCore's
// description structs (their defaults checked against DiligentCore's headers), and DiligentCore's mapping of those to
// Vulkan (VulkanTypeConversions.cpp: RasterizerStateDesc_To_VkRasterizationStateCI,
// DepthStencilStateDesc_To_VkDepthStencilStateCI, BlendStateDesc_To_VkBlendStateCI).
#include "reference_pipeline.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <memory>

#include <rex/cvar.h>
#include <rex/graphics/pipeline/texture/info.h>
#include <rex/graphics/pipeline/texture/util.h>
#include <rex/graphics/register_file.h>
#include <rex/graphics/registers.h>
#include <rex/graphics/util/draw.h>
#include <rex/graphics/xenos.h>
#include <rex/logging/api.h>
#include <rex/math.h>
#include <rex/ui/graphics_util.h>

#include "diligent_view.h"

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>

namespace rg = rex::graphics;
namespace reg = rex::graphics::reg;
namespace xenos = rex::graphics::xenos;
namespace draw_util = rex::graphics::draw_util;
using namespace dl;

// What util/draw.cpp links against outside the functions the test calls. The cvars keep their defaults and nothing
// is logged. The texture, float24 and fixed point helpers serve the viewport and resolve functions, which this test
// does not call: they stop the test if they ever run.
namespace rex::cvar {
std::optional<size_t> RegisterFlag(FlagEntry) { return std::nullopt; }
void UnregisterFlag(std::string_view) {}
}  // namespace rex::cvar
namespace rex {
LogCategoryId RegisterLogCategory(const char*) { return LogCategoryId(0); }
spdlog::logger* GetLoggerRaw(LogCategoryId) { return nullptr; }
bool bit_scan_forward(uint32_t v, uint32_t* out) {
  if (!v) return false;
  *out = uint32_t(__builtin_ctz(v));
  return true;
}
bool bit_scan_forward(uint64_t v, uint32_t* out) {
  if (!v) return false;
  *out = uint32_t(__builtin_ctzll(v));
  return true;
}
uint8_t lzcnt(uint32_t v) { return uint8_t(v ? __builtin_clz(v) : 32); }
uint8_t lzcnt(uint64_t v) { return uint8_t(v ? __builtin_clzll(v) : 64); }
}  // namespace rex
namespace rex::graphics {
RegisterFile::RegisterFile() { std::memset(values, 0, sizeof(values)); }
const FormatInfo* FormatInfo::Get(uint32_t) { std::abort(); }
namespace texture_util {
int32_t GetTiledOffset2D(int32_t, int32_t, uint32_t, uint32_t) { std::abort(); }
int32_t GetTiledOffset3D(int32_t, int32_t, int32_t, uint32_t, uint32_t, uint32_t) { std::abort(); }
uint32_t GetTiledAddressUpperBound2D(uint32_t, uint32_t, uint32_t, uint32_t) { std::abort(); }
uint32_t GetTiledAddressUpperBound3D(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) { std::abort(); }
}  // namespace texture_util
namespace xenos {
uint32_t Float32To20e4(float, bool) { std::abort(); }
float Float20e4To32(uint32_t) { std::abort(); }
const char* GetColorRenderTargetFormatName(ColorRenderTargetFormat) { return ""; }
const char* GetDepthRenderTargetFormatName(DepthRenderTargetFormat) { return ""; }
}  // namespace xenos
}  // namespace rex::graphics
namespace rex::ui {
int32_t FloatToD3D11Fixed16p8(float) { std::abort(); }
}  // namespace rex::ui

namespace ref {
namespace {

// NativeXRenderer's helpers (draw.cpp), as read.
BLEND_FACTOR BlendFactor(xenos::BlendFactor factor, bool alpha) {
  switch (uint32_t(factor)) {
    case 1: return BLEND_FACTOR_ONE;
    case 4: return alpha ? BLEND_FACTOR_SRC_ALPHA : BLEND_FACTOR_SRC_COLOR;
    case 5: return alpha ? BLEND_FACTOR_INV_SRC_ALPHA : BLEND_FACTOR_INV_SRC_COLOR;
    case 6: return BLEND_FACTOR_SRC_ALPHA;
    case 7: return BLEND_FACTOR_INV_SRC_ALPHA;
    case 8: return alpha ? BLEND_FACTOR_DEST_ALPHA : BLEND_FACTOR_DEST_COLOR;
    case 9: return alpha ? BLEND_FACTOR_INV_DEST_ALPHA : BLEND_FACTOR_INV_DEST_COLOR;
    case 10: return BLEND_FACTOR_DEST_ALPHA;
    case 11: return BLEND_FACTOR_INV_DEST_ALPHA;
    case 12: case 14: return BLEND_FACTOR_BLEND_FACTOR;
    case 13: case 15: return BLEND_FACTOR_INV_BLEND_FACTOR;
    case 16: return BLEND_FACTOR_SRC_ALPHA_SAT;
    default: return BLEND_FACTOR_ZERO;
  }
}
BLEND_OPERATION BlendOp(xenos::BlendOp op) {
  switch (op) {
    case xenos::BlendOp::kSubtract: return BLEND_OPERATION_SUBTRACT;
    case xenos::BlendOp::kMin: return BLEND_OPERATION_MIN;
    case xenos::BlendOp::kMax: return BLEND_OPERATION_MAX;
    case xenos::BlendOp::kRevSubtract: return BLEND_OPERATION_REV_SUBTRACT;
    default: return BLEND_OPERATION_ADD;
  }
}
uint8_t Compare(xenos::CompareFunction function) { return uint8_t(uint32_t(function) + 1); }
uint8_t Stencil(xenos::StencilOp op) { return uint8_t(uint32_t(op) + 1); }

// NativeXRenderer's PipelineState (pipelines.h), the fields this test needs.
struct PipelineState {
  uint8_t render_target_count, cull_mode, front_counter_clockwise, wireframe, depth_clip, depth_enable, depth_write,
      depth_func, stencil_enable, stencil_read_mask, stencil_write_mask;
  uint8_t stencil_front[4], stencil_back[4];
  int32_t depth_bias;
  float slope_scaled_depth_bias;
  struct Target {
    uint8_t blend_enable, src, dst, op, src_alpha, dst_alpha, op_alpha, write_mask;
  } targets[4];
};

// DiligentCore's Vulkan mapping (VulkanTypeConversions.cpp), as read. An undefined value maps to what its table
// holds there: 0.
uint32_t vk_compare(COMPARISON_FUNCTION f) {
  switch (f) {
    case COMPARISON_FUNC_NEVER: return VK_COMPARE_OP_NEVER;
    case COMPARISON_FUNC_LESS: return VK_COMPARE_OP_LESS;
    case COMPARISON_FUNC_EQUAL: return VK_COMPARE_OP_EQUAL;
    case COMPARISON_FUNC_LESS_EQUAL: return VK_COMPARE_OP_LESS_OR_EQUAL;
    case COMPARISON_FUNC_GREATER: return VK_COMPARE_OP_GREATER;
    case COMPARISON_FUNC_NOT_EQUAL: return VK_COMPARE_OP_NOT_EQUAL;
    case COMPARISON_FUNC_GREATER_EQUAL: return VK_COMPARE_OP_GREATER_OR_EQUAL;
    default: return VK_COMPARE_OP_ALWAYS;
  }
}
uint32_t vk_stencil(STENCIL_OP op) {
  switch (op) {
    case STENCIL_OP_ZERO: return VK_STENCIL_OP_ZERO;
    case STENCIL_OP_REPLACE: return VK_STENCIL_OP_REPLACE;
    case STENCIL_OP_INCR_SAT: return VK_STENCIL_OP_INCREMENT_AND_CLAMP;
    case STENCIL_OP_DECR_SAT: return VK_STENCIL_OP_DECREMENT_AND_CLAMP;
    case STENCIL_OP_INVERT: return VK_STENCIL_OP_INVERT;
    case STENCIL_OP_INCR_WRAP: return VK_STENCIL_OP_INCREMENT_AND_WRAP;
    case STENCIL_OP_DECR_WRAP: return VK_STENCIL_OP_DECREMENT_AND_WRAP;
    default: return VK_STENCIL_OP_KEEP;
  }
}
uint32_t vk_blend(BLEND_FACTOR f) {
  switch (f) {
    case BLEND_FACTOR_ONE: return VK_BLEND_FACTOR_ONE;
    case BLEND_FACTOR_SRC_COLOR: return VK_BLEND_FACTOR_SRC_COLOR;
    case BLEND_FACTOR_INV_SRC_COLOR: return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
    case BLEND_FACTOR_SRC_ALPHA: return VK_BLEND_FACTOR_SRC_ALPHA;
    case BLEND_FACTOR_INV_SRC_ALPHA: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    case BLEND_FACTOR_DEST_ALPHA: return VK_BLEND_FACTOR_DST_ALPHA;
    case BLEND_FACTOR_INV_DEST_ALPHA: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
    case BLEND_FACTOR_DEST_COLOR: return VK_BLEND_FACTOR_DST_COLOR;
    case BLEND_FACTOR_INV_DEST_COLOR: return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
    case BLEND_FACTOR_SRC_ALPHA_SAT: return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
    case BLEND_FACTOR_BLEND_FACTOR: return VK_BLEND_FACTOR_CONSTANT_COLOR;
    case BLEND_FACTOR_INV_BLEND_FACTOR: return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
    default: return VK_BLEND_FACTOR_ZERO;
  }
}
uint32_t vk_op(BLEND_OPERATION op) {
  switch (op) {
    case BLEND_OPERATION_SUBTRACT: return VK_BLEND_OP_SUBTRACT;
    case BLEND_OPERATION_REV_SUBTRACT: return VK_BLEND_OP_REVERSE_SUBTRACT;
    case BLEND_OPERATION_MIN: return VK_BLEND_OP_MIN;
    case BLEND_OPERATION_MAX: return VK_BLEND_OP_MAX;
    default: return VK_BLEND_OP_ADD;
  }
}
uint32_t vk_mask(COLOR_MASK mask) {
  uint32_t flags = 0;
  if (mask & COLOR_MASK_RED) flags |= VK_COLOR_COMPONENT_R_BIT;
  if (mask & COLOR_MASK_GREEN) flags |= VK_COLOR_COMPONENT_G_BIT;
  if (mask & COLOR_MASK_BLUE) flags |= VK_COLOR_COMPONENT_B_BIT;
  if (mask & COLOR_MASK_ALPHA) flags |= VK_COLOR_COMPONENT_A_BIT;
  return flags;
}

}  // namespace

int32_t integer_offset(uint32_t depth_format, float offset) {
  return draw_util::GetD3D10IntegerPolygonOffset(xenos::DepthRenderTargetFormat(depth_format), offset);
}

void pipeline(const std::vector<RegisterWrite>& writes, bool has_pixel_shader, uint32_t pixel_writes, uint32_t bound,
              float target_scale, const PipelineCaps& caps, const ViewportArgs& viewport, PipelineResult& out) {
  std::memset(&out, 0, sizeof(out));
  auto file = std::make_unique<rg::RegisterFile>();
  rg::RegisterFile& regs = *file;
  for (const RegisterWrite& w : writes) regs[w.reg] = w.value;

  // DrawInternal, before the targets.
  bool polygonal = draw_util::IsPrimitivePolygonal(regs);
  out.polygonal = polygonal;
  out.rasterizes = draw_util::IsRasterizationPotentiallyDone(regs, polygonal);
  reg::RB_DEPTHCONTROL depth_control = draw_util::GetNormalizedDepthControl(regs);
  out.depth_control = depth_control.value;
  uint32_t color_mask = has_pixel_shader ? draw_util::GetNormalizedColorMask(regs, pixel_writes) : 0;
  out.color_mask = color_mask;
  draw_util::Scissor scissor;
  draw_util::GetScissor(regs, scissor);
  out.scissor[0] = scissor.offset[0], out.scissor[1] = scissor.offset[1];
  out.scissor[2] = scissor.extent[0], out.scissor[3] = scissor.extent[1];
  draw_util::ViewportInfo info;
  draw_util::GetHostViewportInfo(regs, viewport.scale_x, viewport.scale_y, viewport.origin_bottom_left, viewport.x_max,
                                 viewport.y_max, viewport.allow_reverse_z, depth_control, false,
                                 viewport.full_float24_in_0_to_1, viewport.pixel_shader_writes_depth, info);
  for (uint32_t i = 0; i < 2; ++i) out.viewport_offset[i] = info.xy_offset[i], out.viewport_extent[i] = info.xy_extent[i];
  out.z_min = info.z_min, out.z_max = info.z_max;
  for (uint32_t i = 0; i < 3; ++i) out.ndc_scale[i] = info.ndc_scale[i], out.ndc_offset[i] = info.ndc_offset[i];

  // "Render targets": `bound` says which of targets[0..4] exist. MSAA twins are left out (one sample everywhere).
  uint32_t render_target_count = 0;
  PipelineState state;
  std::memset(&state, 0, sizeof(state));
  bool depth = (depth_control.z_enable || depth_control.stencil_enable) && (bound & 0x10);
  for (uint32_t i = 0; i < 4; ++i) {
    if (!((color_mask >> (4 * i)) & 0xF)) continue;
    if (!(bound & (1u << i))) {
      color_mask &= ~(0xFu << (4 * i));
      continue;
    }
    render_target_count = i + 1;
  }
  out.final_color_mask = color_mask;
  if (!render_target_count && !depth) return;
  out.draws = true;

  // "Pipeline state".
  state.render_target_count = uint8_t(render_target_count);
  auto mode_cntl = regs.Get<reg::PA_SU_SC_MODE_CNTL>();
  auto clip_cntl = regs.Get<reg::PA_CL_CLIP_CNTL>();
  state.cull_mode = uint8_t(CULL_MODE_NONE);
  if (polygonal) {
    if (mode_cntl.cull_front) state.cull_mode = uint8_t(CULL_MODE_FRONT);
    if (mode_cntl.cull_back) state.cull_mode = uint8_t(CULL_MODE_BACK);
    xenos::PolygonType polygon_type = xenos::PolygonType::kTriangles;
    if (mode_cntl.poly_mode == xenos::PolygonModeEnable::kDualMode) {
      if (!mode_cntl.cull_front) polygon_type = std::min(polygon_type, mode_cntl.polymode_front_ptype);
      if (!mode_cntl.cull_back) polygon_type = std::min(polygon_type, mode_cntl.polymode_back_ptype);
    }
    state.wireframe = polygon_type != xenos::PolygonType::kTriangles && caps.wireframe;
    state.front_counter_clockwise = mode_cntl.face ? 0 : 1;
  }
  state.depth_clip = !(clip_cntl.clip_disable && caps.depth_clamp);
  uint8_t stencil_reference = 0;
  if (depth) {
    state.depth_enable = depth_control.z_enable;
    state.depth_write = depth_control.z_enable && depth_control.z_write_enable;
    state.depth_func = depth_control.z_enable ? Compare(depth_control.zfunc) : Compare(xenos::CompareFunction::kAlways);
    if (depth_control.stencil_enable) {
      state.stencil_enable = 1;
      state.stencil_front[0] = Stencil(depth_control.stencilfail);
      state.stencil_front[1] = Stencil(depth_control.stencilzfail);
      state.stencil_front[2] = Stencil(depth_control.stencilzpass);
      state.stencil_front[3] = Compare(depth_control.stencilfunc);
      bool back = polygonal && depth_control.backface_enable;
      state.stencil_back[0] = back ? Stencil(depth_control.stencilfail_bf) : state.stencil_front[0];
      state.stencil_back[1] = back ? Stencil(depth_control.stencilzfail_bf) : state.stencil_front[1];
      state.stencil_back[2] = back ? Stencil(depth_control.stencilzpass_bf) : state.stencil_front[2];
      state.stencil_back[3] = back ? Compare(depth_control.stencilfunc_bf) : state.stencil_front[3];
      auto ref_mask = regs.Get<reg::RB_STENCILREFMASK>(back && mode_cntl.cull_front ? rg::XE_GPU_REG_RB_STENCILREFMASK_BF
                                                                                    : rg::XE_GPU_REG_RB_STENCILREFMASK);
      state.stencil_read_mask = uint8_t(ref_mask.stencilmask);
      state.stencil_write_mask = uint8_t(ref_mask.stencilwritemask);
      stencil_reference = uint8_t(ref_mask.stencilref);
    }
    float slope = 0.0f, constant = 0.0f;
    draw_util::GetPreferredFacePolygonOffset(regs, polygonal, slope, constant);
    state.depth_bias = draw_util::GetD3D10IntegerPolygonOffset(regs.Get<reg::RB_DEPTH_INFO>().depth_format, constant);
    state.slope_scaled_depth_bias = slope * xenos::kPolygonOffsetScaleSubpixelUnit * target_scale;
  } else {
    state.depth_func = Compare(xenos::CompareFunction::kAlways);
  }
  for (uint32_t i = 0; i < render_target_count; ++i) {
    PipelineState::Target& target = state.targets[i];
    target.write_mask = uint8_t((color_mask >> (4 * i)) & 0xF);
    if (!target.write_mask) continue;
    auto blend = regs.Get<reg::RB_BLENDCONTROL>(reg::RB_BLENDCONTROL::rt_register_indices[i]);
    target.src = uint8_t(BlendFactor(blend.color_srcblend, false));
    target.dst = uint8_t(BlendFactor(blend.color_destblend, false));
    target.op = uint8_t(BlendOp(blend.color_comb_fcn));
    target.src_alpha = uint8_t(BlendFactor(blend.alpha_srcblend, true));
    target.dst_alpha = uint8_t(BlendFactor(blend.alpha_destblend, true));
    target.op_alpha = uint8_t(BlendOp(blend.alpha_comb_fcn));
    target.blend_enable = !(target.src == BLEND_FACTOR_ONE && target.dst == BLEND_FACTOR_ZERO &&
                            target.op == BLEND_OPERATION_ADD && target.src_alpha == BLEND_FACTOR_ONE &&
                            target.dst_alpha == BLEND_FACTOR_ZERO && target.op_alpha == BLEND_OPERATION_ADD);
    if (!target.blend_enable) target.src = target.dst = target.op = target.src_alpha = target.dst_alpha = target.op_alpha = 0;
  }
  bool guest_msaa = regs.Get<reg::RB_SURFACE_INFO>().msaa_samples != xenos::MsaaSamples::k1X;
  bool alpha_to_coverage_blended = (guest_msaa ? caps.alpha_to_coverage_msaa : caps.alpha_to_coverage_one) &&
                                   has_pixel_shader && regs.Get<reg::RB_COLORCONTROL>().alpha_to_mask_enable;
  if (alpha_to_coverage_blended) {
    for (uint32_t i = 0; i < render_target_count; ++i) {
      PipelineState::Target& target = state.targets[i];
      if (!target.write_mask || target.blend_enable) continue;
      target.blend_enable = 1;
      target.src = target.src_alpha = uint8_t(BLEND_FACTOR_SRC_ALPHA);
      target.dst = target.dst_alpha = uint8_t(BLEND_FACTOR_INV_SRC_ALPHA);
      target.op = target.op_alpha = uint8_t(BLEND_OPERATION_ADD);
    }
  }

  // PipelineCache::Get: DiligentCore's descriptions. Every field is set but the stencil faces without stencil and
  // the factors of a target that does not blend, which keep DiligentCore's defaults.
  const FILL_MODE fill = state.wireframe ? FILL_MODE_WIREFRAME : FILL_MODE_SOLID;
  const CULL_MODE cull = CULL_MODE(state.cull_mode);
  const bool front_ccw = state.front_counter_clockwise != 0;
  const bool depth_clip = state.depth_clip != 0;
  const int32_t depth_bias = state.depth_bias;
  const float slope_bias = state.slope_scaled_depth_bias;
  const COMPARISON_FUNCTION depth_func = COMPARISON_FUNCTION(state.depth_func);
  StencilOpDesc front_face, back_face;
  auto face = [](const uint8_t (&ops)[4]) {
    StencilOpDesc desc;
    desc.StencilFailOp = STENCIL_OP(ops[0]);
    desc.StencilDepthFailOp = STENCIL_OP(ops[1]);
    desc.StencilPassOp = STENCIL_OP(ops[2]);
    desc.StencilFunc = COMPARISON_FUNCTION(ops[3]);
    return desc;
  };
  if (state.stencil_enable) {
    front_face = face(state.stencil_front);
    back_face = face(state.stencil_back);
  }
  RenderTargetBlendDesc blend_targets[4];
  for (uint32_t i = 0; i < 4; ++i) {
    const PipelineState::Target& t = state.targets[i];
    RenderTargetBlendDesc& target = blend_targets[i];
    target.BlendEnable = t.blend_enable != 0;
    if (t.blend_enable) {
      target.SrcBlend = BLEND_FACTOR(t.src);
      target.DestBlend = BLEND_FACTOR(t.dst);
      target.BlendOp = BLEND_OPERATION(t.op);
      target.SrcBlendAlpha = BLEND_FACTOR(t.src_alpha);
      target.DestBlendAlpha = BLEND_FACTOR(t.dst_alpha);
      target.BlendOpAlpha = BLEND_OPERATION(t.op_alpha);
    }
    target.RenderTargetWriteMask = t.write_mask;
  }

  // DiligentCore's Vulkan create info (independent blend: each attachment its own).
  out.attachments = render_target_count;
  out.depth_target = depth;
  out.depth_clamp = depth_clip ? VK_FALSE : VK_TRUE;
  out.polygon_mode = fill == FILL_MODE_WIREFRAME ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL;
  out.cull_mode = cull == CULL_MODE_FRONT ? VK_CULL_MODE_FRONT_BIT
                  : cull == CULL_MODE_BACK ? VK_CULL_MODE_BACK_BIT
                                           : VK_CULL_MODE_NONE;
  out.front_face = front_ccw ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE;
  out.depth_bias_enable = depth_bias != 0 || slope_bias != 0.f;
  out.depth_bias_constant = static_cast<float>(depth_bias);
  out.depth_bias_slope = slope_bias;
  out.depth_test = state.depth_enable ? VK_TRUE : VK_FALSE;
  out.depth_write = state.depth_write ? VK_TRUE : VK_FALSE;
  out.depth_compare = vk_compare(depth_func);
  out.stencil_test = state.stencil_enable ? VK_TRUE : VK_FALSE;
  auto stencil = [](const StencilOpDesc& desc, uint32_t (&o)[4]) {
    o[0] = vk_stencil(desc.StencilFailOp);
    o[1] = vk_stencil(desc.StencilPassOp);
    o[2] = vk_stencil(desc.StencilDepthFailOp);
    o[3] = vk_compare(desc.StencilFunc);
  };
  stencil(front_face, out.front);
  stencil(back_face, out.back);
  out.compare_mask = state.stencil_read_mask;
  out.write_mask = state.stencil_write_mask;
  out.reference = stencil_reference;
  for (uint32_t i = 0; i < render_target_count; ++i) {
    const RenderTargetBlendDesc& t = blend_targets[i];
    PipelineResult::Target& o = out.targets[i];
    o.enable = t.BlendEnable;
    o.src = vk_blend(t.SrcBlend), o.dst = vk_blend(t.DestBlend), o.op = vk_op(t.BlendOp);
    o.src_alpha = vk_blend(t.SrcBlendAlpha), o.dst_alpha = vk_blend(t.DestBlendAlpha);
    o.op_alpha = vk_op(t.BlendOpAlpha);
    o.write_mask = vk_mask(COLOR_MASK(t.RenderTargetWriteMask));
  }
}

}  // namespace ref
