// The fixed function state of a host draw (task T-0041). pipeline_state.h says what it is and where the rules
// come from. Each rule names the code it was read in; test/run.py checks the whole against that code.
#include "pipeline_state.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string_view>
#include <utility>

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>

#include "../../device/src/state.h"

namespace bf::render::draw {

namespace {

uint32_t bits(uint32_t value, uint32_t shift, uint32_t count) { return (value >> shift) & ((1u << count) - 1); }

// A signed field of `count` bits.
int32_t signed_bits(uint32_t value, uint32_t shift, uint32_t count) {
  return int32_t(bits(value, shift, count) << (32 - count)) >> (32 - count);
}

// RB_MODECONTROL edram_mode.
constexpr uint32_t kColorDepth = 4, kDepthOnly = 5;
// SQ_PROGRAM_CNTL vs_export_mode.
constexpr uint32_t kMultipass = 7;
// CompareFunction.
constexpr uint32_t kAlways = 7;

// RB_DEPTHCONTROL.
struct DepthControl {
  uint32_t value;
  bool stencil() const { return value & 1; }
  bool z() const { return (value >> 1) & 1; }
  bool z_write() const { return (value >> 2) & 1; }
  uint32_t zfunc() const { return bits(value, 4, 3); }
  bool backface() const { return (value >> 7) & 1; }
  uint32_t func() const { return bits(value, 8, 3); }
  uint32_t fail() const { return bits(value, 11, 3); }
  uint32_t zpass() const { return bits(value, 14, 3); }
  uint32_t zfail() const { return bits(value, 17, 3); }
  uint32_t func_back() const { return bits(value, 20, 3); }
  uint32_t fail_back() const { return bits(value, 23, 3); }
  uint32_t zpass_back() const { return bits(value, 26, 3); }
  uint32_t zfail_back() const { return bits(value, 29, 3); }
};

// PA_SU_SC_MODE_CNTL.
struct ModeControl {
  uint32_t value;
  bool cull_front() const { return value & 1; }
  bool cull_back() const { return (value >> 1) & 1; }
  bool face() const { return (value >> 2) & 1; }
  uint32_t poly_mode() const { return bits(value, 3, 2); }
  uint32_t front_type() const { return bits(value, 5, 3); }
  uint32_t back_type() const { return bits(value, 8, 3); }
  bool offset_front() const { return (value >> 11) & 1; }
  bool offset_back() const { return (value >> 12) & 1; }
  bool offset_para() const { return (value >> 13) & 1; }
};

float as_float(uint32_t value) {
  float f;
  std::memcpy(&f, &value, 4);
  return f;
}

// The SDK's IsPrimitivePolygonal: patches of triangles and quads with tessellation on, else the types drawn as
// triangles. Rectangle lists are not (the SDK leaves their faces alone).
bool polygonal(const FixedRegisters& regs) {
  const uint32_t type = bits(regs.draw_initiator, 0, 6);
  if (bits(regs.output_path, 0, 2) == 1 && (type == 0x11 || type == 0x12)) return true;
  switch (type) {
    case 0x04:  // triangle list
    case 0x05:  // triangle fan
    case 0x06:  // triangle strip
    case 0x07:  // triangle with flags
    case 0x0D:  // quad list
    case 0x0E:  // quad strip
    case 0x0F:  // polygon
      return true;
    default:
      return false;
  }
}

// The SDK's GetColorRenderTargetFormatComponentCount. The formats it does not list (8, 9, 11, 13) give 0, so such a
// target is never written.
uint32_t components(uint32_t format) {
  switch (format) {
    case 0: case 1: case 2: case 3: case 5: case 7: case 10: case 12:
      return 4;
    case 4: case 6: case 15:
      return 2;
    case 14:
      return 1;
    default:
      return 0;
  }
}

// NativeXRenderer's BlendFactor, then DiligentCore's mapping to Vulkan. The alpha channel takes the alpha version of
// a color factor; the constant alpha factors become the constant color ones.
uint8_t blend_factor(uint32_t factor, bool alpha) {
  switch (factor) {
    case 1: return VK_BLEND_FACTOR_ONE;
    case 4: return alpha ? VK_BLEND_FACTOR_SRC_ALPHA : VK_BLEND_FACTOR_SRC_COLOR;
    case 5: return alpha ? VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA : VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
    case 6: return VK_BLEND_FACTOR_SRC_ALPHA;
    case 7: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    case 8: return alpha ? VK_BLEND_FACTOR_DST_ALPHA : VK_BLEND_FACTOR_DST_COLOR;
    case 9: return alpha ? VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA : VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
    case 10: return VK_BLEND_FACTOR_DST_ALPHA;
    case 11: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
    case 12: case 14: return VK_BLEND_FACTOR_CONSTANT_COLOR;
    case 13: case 15: return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
    case 16: return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
    default: return VK_BLEND_FACTOR_ZERO;
  }
}

// NativeXRenderer's BlendOp. The values 5 to 7 add.
uint8_t blend_op(uint32_t op) {
  switch (op) {
    case 1: return VK_BLEND_OP_SUBTRACT;
    case 2: return VK_BLEND_OP_MIN;
    case 3: return VK_BLEND_OP_MAX;
    case 4: return VK_BLEND_OP_REVERSE_SUBTRACT;
    default: return VK_BLEND_OP_ADD;
  }
}

// The guest's compare functions and stencil operations are Vulkan's, value for value.
static_assert(VK_COMPARE_OP_NEVER == 0 && VK_COMPARE_OP_LESS == 1 && VK_COMPARE_OP_EQUAL == 2 &&
              VK_COMPARE_OP_LESS_OR_EQUAL == 3 && VK_COMPARE_OP_GREATER == 4 && VK_COMPARE_OP_NOT_EQUAL == 5 &&
              VK_COMPARE_OP_GREATER_OR_EQUAL == 6 && VK_COMPARE_OP_ALWAYS == 7);
static_assert(VK_STENCIL_OP_KEEP == 0 && VK_STENCIL_OP_ZERO == 1 && VK_STENCIL_OP_REPLACE == 2 &&
              VK_STENCIL_OP_INCREMENT_AND_CLAMP == 3 && VK_STENCIL_OP_DECREMENT_AND_CLAMP == 4 &&
              VK_STENCIL_OP_INVERT == 5 && VK_STENCIL_OP_INCREMENT_AND_WRAP == 6 &&
              VK_STENCIL_OP_DECREMENT_AND_WRAP == 7);

// A float to int32 as the x86 conversion the SDK's code compiles to does it: out of range and NaN give INT32_MIN.
int32_t to_int(float value) {
  if (!(value >= -2147483648.0f && value < 2147483648.0f)) return INT32_MIN;
  return int32_t(value);
}

// The SDK's GetPreferredFacePolygonOffset: the front offset if it applies and is not culled, else the back one; for
// points and lines the front one when the para enable is set.
void preferred_offset(const FixedRegisters& regs, bool is_polygonal, float& scale, float& offset) {
  const ModeControl mode{regs.mode_control};
  scale = 0.0f, offset = 0.0f;
  if (is_polygonal) {
    if (mode.offset_front() && !mode.cull_front()) {
      scale = as_float(regs.polygon_offset[0]);
      offset = as_float(regs.polygon_offset[1]);
    }
    // A NaN counts as set, as in the SDK's `!scale && !offset`.
    if (mode.offset_back() && !mode.cull_back() && !scale && !offset) {
      scale = as_float(regs.polygon_offset[2]);
      offset = as_float(regs.polygon_offset[3]);
    }
  } else if (mode.offset_para()) {
    scale = as_float(regs.polygon_offset[0]);
    offset = as_float(regs.polygon_offset[1]);
  }
}

// The SDK's clamp_float: a NaN gives the minimum.
float clamp_float(float value, float low, float high) {
  const float above = std::isgreater(value, low) ? value : low;
  return std::isless(above, high) ? above : high;
}

}  // namespace

FixedRegisters fixed_registers(const bf::device::State& s, uint32_t program_control, uint32_t draw_initiator) {
  // The places of the fields in the XDK's device, which give their registers (docs/renderer-draw.md).
  static_assert(decltype(s.depth.control)::kOffset == 10548 && decltype(s.raster.control)::kOffset == 10568 &&
                decltype(s.programs.mode)::kOffset == 10580 && decltype(s.depth.reference)::kOffset == 10496 &&
                decltype(s.raster.depth_offset)::kOffset == 10832 &&
                decltype(s.tessellation.output_path)::kOffset == 10612 &&
                decltype(s.view.transform)::kOffset == 10504 && decltype(s.raster.transform_control)::kOffset == 10572 &&
                decltype(s.raster.vertex_control)::kOffset == 10688);
  FixedRegisters r;
  r.surface_info = s.targets.surface_info.value;
  r.color_info[0] = s.targets.info.value[0];
  r.depth_info = s.targets.info.value[1];
  r.color_info[1] = s.targets.info.value[2];
  r.color_info[2] = s.targets.info.value[3];
  r.color_info[3] = s.targets.info.value[4];
  r.screen_scissor[0] = s.view.screen_scissor.value[0];
  r.screen_scissor[1] = s.view.screen_scissor.value[1];
  r.window_offset = s.view.window_offset.value;
  r.window_scissor[0] = s.view.window_scissor.value[0];
  r.window_scissor[1] = s.view.window_scissor.value[1];
  r.color_mask = s.targets.color_mask.value;
  r.stencil_back = s.depth.reference_back.value;
  r.stencil = s.depth.reference.value;
  for (uint32_t i = 0; i < 6; ++i) r.viewport[i] = s.view.transform.value[i];
  r.program_control = program_control;
  r.draw_initiator = draw_initiator;
  r.depth_control = s.depth.control.value;
  r.blend_control[0] = s.blend.target0.value;
  for (uint32_t i = 0; i < 3; ++i) r.blend_control[i + 1] = s.blend.target.value[i];
  r.color_control = s.blend.color_control.value;
  r.clip_control = s.raster.clip_control.value;
  r.mode_control = s.raster.control.value;
  r.vte_control = s.raster.transform_control.value;
  r.edram_mode = s.programs.mode.value;
  r.output_path = s.tessellation.output_path.value;
  r.vertex_control = s.raster.vertex_control.value;
  for (uint32_t i = 0; i < 4; ++i) r.polygon_offset[i] = s.raster.depth_offset.value[i];
  return r;
}

Rasterization rasterization(const FixedRegisters& regs, bool pixel_shader, uint32_t pixel_writes) {
  Rasterization out;
  out.pixel_shader = pixel_shader;
  out.polygonal = polygonal(regs);
  const uint32_t edram = bits(regs.edram_mode, 0, 3);
  const bool edram_on = edram == kColorDepth || edram == kDepthOnly;

  // The SDK's IsRasterizationPotentiallyDone.
  const ModeControl mode{regs.mode_control};
  out.rasterizes = edram_on && bits(regs.program_control, 24, 3) != kMultipass && bits(regs.surface_info, 0, 14) &&
                   !(out.polygonal && mode.cull_front() && mode.cull_back());

  // The SDK's GetNormalizedDepthControl: nothing without depth, and a test that always passes and writes nothing
  // is off.
  if (edram_on) {
    DepthControl depth{regs.depth_control};
    if (depth.z() && !depth.z_write() && depth.zfunc() == kAlways) depth.value &= ~2u;
    out.depth_control = depth.value;
  }
  out.uses_depth = (out.depth_control & 3) != 0;

  // The SDK's GetNormalizedColorMask, taken only with a pixel shader: the targets the shader writes with a component
  // that exists, the components the format does not have set.
  if (pixel_shader && edram == kColorDepth) {
    for (uint32_t i = 0; i < 4; ++i) {
      if (!(pixel_writes & (1u << i))) continue;
      const uint32_t format_mask = (1u << components(bits(regs.color_info[i], 16, 4))) - 1;
      uint32_t mask = (regs.color_mask >> (4 * i)) & format_mask;
      if (!mask) continue;
      mask |= 0xF & ~format_mask;
      out.color_mask |= mask << (4 * i);
    }
  }
  return out;
}

int32_t integer_polygon_offset(uint32_t depth_format, float offset) {
  const bool float24 = depth_format == 1;
  // 2^24 / 8 for float24, 2^24 - 1 for unorm24, rounded up: more offset is better than none.
  const float factor = float24 ? 2097152.0f : 16777215.0f;
  uint32_t value = uint32_t(to_int(std::ceil(std::abs(offset) * factor)));
  if (float24) value <<= 3;  // float24 has 3 mantissa bits fewer than float32
  return int32_t(offset < 0 ? 0u - value : value);
}

FixedState over_state(const FixedState& drawn, uint8_t write_mask) {
  FixedState s = drawn;
  s.color_targets = 1;
  s.depth_target = 1;
  s.depth_write = 0;
  s.depth_compare = uint8_t(VK_COMPARE_OP_EQUAL);
  s.stencil_test = 0;
  std::memset(&s.front, 0, sizeof(s.front));
  std::memset(&s.back, 0, sizeof(s.back));
  s.front.compare = s.back.compare = uint8_t(VK_COMPARE_OP_ALWAYS);
  s.stencil_compare_mask = s.stencil_write_mask = 0;
  std::memset(s.padding, 0, sizeof(s.padding));
  std::memset(s.targets, 0, sizeof(s.targets));
  BlendTarget& t = s.targets[0];
  t.src = t.src_alpha = uint8_t(VK_BLEND_FACTOR_ONE);
  t.dst = t.dst_alpha = uint8_t(VK_BLEND_FACTOR_ZERO);
  t.op = t.op_alpha = uint8_t(VK_BLEND_OP_ADD);
  t.write_mask = uint8_t(write_mask & 0xF);
  return s;
}

namespace {
// A target that does not blend, of which nothing is written yet: DiligentCore's defaults.
constexpr BlendTarget kNoBlend{0, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO, VK_BLEND_OP_ADD,
                               VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO, VK_BLEND_OP_ADD, 0};
}  // namespace

FixedState wide_state(const FixedState& drawn, uint32_t color_targets, bool depth) {
  FixedState state = drawn;
  while (state.color_targets < color_targets) state.targets[state.color_targets++] = kNoBlend;
  if (depth) state.depth_target = 1;
  return state;
}

bool fixed_state(const FixedRegisters& regs, const Rasterization& raster, uint32_t bound, float target_scale,
                 const DrawCaps& caps, FixedDraw& out) {
  // NativeXRenderer's DrawInternal from "Render targets" to the alpha to coverage blend, and pipelines.cpp's
  // DiligentCore description, in Vulkan's values.
  out = FixedDraw();
  FixedState& state = out.state;
  std::memset(&state, 0, sizeof(state));
  uint32_t color_mask = raster.color_mask;
  const bool depth = raster.uses_depth && (bound & 0x10);
  uint32_t count = 0;
  for (uint32_t i = 0; i < 4; ++i) {
    if (!((color_mask >> (4 * i)) & 0xF)) continue;
    if (!(bound & (1u << i))) {
      color_mask &= ~(0xFu << (4 * i));
      continue;
    }
    count = i + 1;
  }
  out.color_mask = color_mask;
  if (!count && !depth) return false;
  state.color_targets = uint8_t(count);
  state.depth_target = depth;

  const ModeControl mode{regs.mode_control};
  state.cull_mode = VK_CULL_MODE_NONE;
  state.polygon_mode = VK_POLYGON_MODE_FILL;
  state.front_face = VK_FRONT_FACE_CLOCKWISE;  // DiligentCore's default: not counterclockwise
  if (raster.polygonal) {
    if (mode.cull_front()) state.cull_mode = VK_CULL_MODE_FRONT_BIT;
    if (mode.cull_back()) state.cull_mode = VK_CULL_MODE_BACK_BIT;
    // Dual mode: the smallest type of the faces drawn, points below lines below triangles. DiligentCore has only
    // wireframe, so points draw as lines.
    uint32_t type = 2;
    if (mode.poly_mode() == 1) {
      if (!mode.cull_front()) type = std::min(type, mode.front_type());
      if (!mode.cull_back()) type = std::min(type, mode.back_type());
    }
    if (type != 2 && caps.wireframe) state.polygon_mode = VK_POLYGON_MODE_LINE;
    state.front_face = mode.face() ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE;
  }
  const bool clip_disable = (regs.clip_control >> 16) & 1;
  state.depth_clamp = clip_disable && caps.depth_clamp;

  // Depth and stencil. Without them DiligentCore's defaults: no test, always, keep.
  state.depth_compare = VK_COMPARE_OP_ALWAYS;
  state.front = state.back = {VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_COMPARE_OP_ALWAYS};
  if (depth) {
    const DepthControl control{raster.depth_control};
    state.depth_test = control.z();
    state.depth_write = control.z() && control.z_write();
    state.depth_compare = uint8_t(control.z() ? control.zfunc() : kAlways);
    if (control.stencil()) {
      state.stencil_test = 1;
      state.front = {uint8_t(control.fail()), uint8_t(control.zpass()), uint8_t(control.zfail()),
                     uint8_t(control.func())};
      const bool back = raster.polygonal && control.backface();
      if (back)
        state.back = {uint8_t(control.fail_back()), uint8_t(control.zpass_back()), uint8_t(control.zfail_back()),
                      uint8_t(control.func_back())};
      else
        state.back = state.front;
      // One mask and reference for both faces: the back face's only when back faces alone are drawn.
      const uint32_t ref_mask = back && mode.cull_front() ? regs.stencil_back : regs.stencil;
      out.stencil_reference = uint8_t(bits(ref_mask, 0, 8));
      state.stencil_compare_mask = uint8_t(bits(ref_mask, 8, 8));
      state.stencil_write_mask = uint8_t(bits(ref_mask, 16, 8));
    }
    float slope = 0.0f, constant = 0.0f;
    preferred_offset(regs, raster.polygonal, slope, constant);
    state.depth_bias_constant = integer_polygon_offset(bits(regs.depth_info, 16, 1), constant);
    // The slope is in 1/16 subpixels, and grows with the target's scale (NativeXRenderer's D92).
    state.depth_bias_slope = slope * (1.0f / 16.0f) * target_scale;
  }

  // Blending, for each attachment. A target that does not blend keeps DiligentCore's defaults.
  for (uint32_t i = 0; i < count; ++i) {
    BlendTarget& target = state.targets[i];
    target = kNoBlend;
    target.write_mask = uint8_t((color_mask >> (4 * i)) & 0xF);
    if (!target.write_mask) continue;
    const uint32_t blend = regs.blend_control[i];
    const uint8_t src = blend_factor(bits(blend, 0, 5), false), dst = blend_factor(bits(blend, 8, 5), false);
    const uint8_t op = blend_op(bits(blend, 5, 3));
    const uint8_t src_alpha = blend_factor(bits(blend, 16, 5), true);
    const uint8_t dst_alpha = blend_factor(bits(blend, 24, 5), true);
    const uint8_t op_alpha = blend_op(bits(blend, 21, 3));
    const bool replaces = src == VK_BLEND_FACTOR_ONE && dst == VK_BLEND_FACTOR_ZERO && op == VK_BLEND_OP_ADD &&
                          src_alpha == VK_BLEND_FACTOR_ONE && dst_alpha == VK_BLEND_FACTOR_ZERO &&
                          op_alpha == VK_BLEND_OP_ADD;
    if (replaces) continue;
    target.enable = 1;
    target.src = src, target.dst = dst, target.op = op;
    target.src_alpha = src_alpha, target.dst_alpha = dst_alpha, target.op_alpha = op_alpha;
  }

  // Alpha to coverage on host targets of one sample (NativeXRenderer's D69): a target that does not blend blends by
  // the alpha, on the surfaces the setting names.
  if (alpha_to_coverage_blended(regs, raster.pixel_shader, caps)) {
    for (uint32_t i = 0; i < count; ++i) {
      BlendTarget& target = state.targets[i];
      if (!target.write_mask || target.enable) continue;
      target.enable = 1;
      target.src = target.src_alpha = VK_BLEND_FACTOR_SRC_ALPHA;
      target.dst = target.dst_alpha = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
      target.op = target.op_alpha = VK_BLEND_OP_ADD;
    }
  }
  return true;
}

void alpha_to_coverage_setting(const char* value, DrawCaps& caps) {
  const std::string_view v = value ? std::string_view(value) : std::string_view("blend");
  caps.alpha_to_coverage_blend_msaa = v != "dither";
  caps.alpha_to_coverage_blend_one = v == "blend";
}

bool alpha_to_coverage_blended(const FixedRegisters& regs, bool pixel_shader, const DrawCaps& caps) {
  const bool guest_msaa = bits(regs.surface_info, 16, 2) != 0;
  const bool alpha_to_mask = (regs.color_control >> 4) & 1;
  return (guest_msaa ? caps.alpha_to_coverage_blend_msaa : caps.alpha_to_coverage_blend_one) && pixel_shader &&
         alpha_to_mask;
}

Viewport viewport(const FixedRegisters& regs, uint32_t depth_control, bool pixel_shader_writes_depth,
                  const ViewportOptions& options) {
  // The SDK's GetHostViewportInfo, without the float24 rounding of the depth range.
  Viewport out{};
  const uint32_t vte = regs.vte_control;
  const float scale_xy[2] = {(vte & 1) ? as_float(regs.viewport[0]) : 1.0f,
                             (vte & 4) ? as_float(regs.viewport[2]) : 1.0f};
  const float scale_z = (vte & 16) ? as_float(regs.viewport[4]) : 1.0f;
  const float offset_base_xy[2] = {(vte & 2) ? as_float(regs.viewport[1]) : 0.0f,
                                   (vte & 8) ? as_float(regs.viewport[3]) : 0.0f};
  const float offset_z = (vte & 32) ? as_float(regs.viewport[5]) : 0.0f;
  // The window offset when vertices take it, and half a pixel for pixel centres at .0, as Direct3D 9 has them.
  float offset_add_xy[2] = {};
  if ((regs.mode_control >> 16) & 1) {
    offset_add_xy[0] += float(signed_bits(regs.window_offset, 0, 15));
    offset_add_xy[1] += float(signed_bits(regs.window_offset, 16, 15));
  }
  if (options.half_pixel_offset && !(regs.vertex_control & 1)) {
    offset_add_xy[0] += 0.5f;
    offset_add_xy[1] += 0.5f;
  }
  const uint32_t resolution_scale[2] = {options.scale_x, options.scale_y};
  const uint32_t xy_max_unscaled[2] = {options.x_max / options.scale_x, options.y_max / options.scale_y};
  float z_min, z_max, ndc_scale[3], ndc_offset[3];
  if ((regs.clip_control >> 16) & 1) {
    // No clipping: the whole of the largest texture, the position in pixels.
    for (uint32_t i = 0; i < 2; ++i) {
      out.xy_offset[i] = 0;
      const uint32_t extent = std::min(8192u, xy_max_unscaled[i]);
      out.xy_extent[i] = extent * resolution_scale[i];
      const float extent_float = float(extent);
      const float pixels_to_ndc = 2.0f / extent_float;
      ndc_scale[i] = scale_xy[i] * pixels_to_ndc;
      ndc_offset[i] = (offset_base_xy[i] - extent_float * 0.5f + offset_add_xy[i]) * pixels_to_ndc;
    }
    z_min = 0.0f;
    z_max = 1.0f;
    ndc_scale[2] = scale_z;
    ndc_offset[2] = offset_z;
  } else {
    for (uint32_t i = 0; i < 2; ++i) {
      const float offset_axis = offset_base_xy[i] + offset_add_xy[i];
      const float scale_axis = scale_xy[i];
      const float scale_abs = std::abs(scale_xy[i]);
      const float axis_max = float(xy_max_unscaled[i]);
      const uint32_t axis_0 = uint32_t(clamp_float(offset_axis - scale_abs, 0.0f, axis_max));
      const uint32_t axis_1 = uint32_t(clamp_float(offset_axis + scale_abs, 0.0f, axis_max));
      const uint32_t extent = axis_1 - axis_0;
      out.xy_offset[i] = axis_0 * resolution_scale[i];
      out.xy_extent[i] = extent * resolution_scale[i];
      if (extent) {
        const float extent_float = float(extent);
        ndc_scale[i] = scale_axis * 2.0f / extent_float;
        ndc_offset[i] = (offset_axis - (float(axis_0) + extent_float * 0.5f)) * 2.0f / extent_float;
      } else {
        ndc_scale[i] = 1.0f;
        ndc_offset[i] = 0.0f;
      }
    }
    // The clip space of Direct3D has z from 0 to w; else it is from minus w to w.
    float clip_offset_z, clip_scale_z;
    if ((regs.clip_control >> 19) & 1) {
      clip_offset_z = offset_z;
      clip_scale_z = scale_z;
      ndc_scale[2] = 1.0f;
      ndc_offset[2] = 0.0f;
    } else {
      clip_offset_z = offset_z - scale_z;
      clip_scale_z = scale_z * 2.0f;
      ndc_scale[2] = 0.5f;
      ndc_offset[2] = 0.5f;
    }
    if (pixel_shader_writes_depth) {
      z_min = 0.0f;
      z_max = 1.0f;
    } else {
      z_min = clamp_float(clip_offset_z, 0.0f, 1.0f);
      z_max = clamp_float(clip_offset_z + clip_scale_z, 0.0f, 1.0f);
      if (!options.allow_reverse_z && z_min > z_max) {
        std::swap(z_min, z_max);
        ndc_scale[2] = -ndc_scale[2];
        ndc_offset[2] = 1.0f - ndc_offset[2];
      }
    }
  }
  if (((depth_control >> 1) & 1) && bits(regs.depth_info, 16, 1) == 1 && options.full_float24_in_0_to_1) {
    z_min *= 0.5f;
    z_max *= 0.5f;
  }
  out.z_min = z_min;
  out.z_max = z_max;
  if (options.origin_bottom_left) {
    ndc_scale[1] = -ndc_scale[1];
    ndc_offset[1] = -ndc_offset[1];
  }
  for (uint32_t i = 0; i < 3; ++i) {
    out.ndc_scale[i] = ndc_scale[i];
    out.ndc_offset[i] = ndc_offset[i];
  }
  return out;
}

Scissor scissor(const FixedRegisters& regs, bool clamp_to_surface_pitch) {
  // The SDK's GetScissor.
  int32_t tl_x = int32_t(bits(regs.window_scissor[0], 0, 14)), tl_y = int32_t(bits(regs.window_scissor[0], 16, 14));
  int32_t br_x = int32_t(bits(regs.window_scissor[1], 0, 14)), br_y = int32_t(bits(regs.window_scissor[1], 16, 14));
  if (!(regs.window_scissor[0] >> 31)) {
    const int32_t x = signed_bits(regs.window_offset, 0, 15), y = signed_bits(regs.window_offset, 16, 15);
    tl_x += x, tl_y += y, br_x += x, br_y += y;
  }
  // The screen scissor: Direct3D 9 keeps it at 0, 0 to 8192, 8192.
  tl_x = std::max(tl_x, signed_bits(regs.screen_scissor[0], 0, 15));
  tl_y = std::max(tl_y, signed_bits(regs.screen_scissor[0], 16, 15));
  br_x = std::min(br_x, signed_bits(regs.screen_scissor[1], 0, 15));
  br_y = std::min(br_y, signed_bits(regs.screen_scissor[1], 16, 15));
  if (clamp_to_surface_pitch) {
    const int32_t pitch = int32_t(bits(regs.surface_info, 0, 14));
    tl_x = std::min(tl_x, pitch);
    br_x = std::min(br_x, pitch);
  }
  // Never negative: an inverted rectangle collapses to nothing.
  tl_x = std::max(tl_x, 0);
  tl_y = std::max(tl_y, 0);
  br_x = std::max(br_x, tl_x);
  br_y = std::max(br_y, tl_y);
  return {{uint32_t(tl_x), uint32_t(tl_y)}, {uint32_t(br_x - tl_x), uint32_t(br_y - tl_y)}};
}

}  // namespace bf::render::draw
