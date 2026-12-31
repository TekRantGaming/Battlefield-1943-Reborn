// The fixed function state of a host draw (task T-0041, point 1, step 3 of docs/renderer-draw.md).
//
// A draw's cull, fill, depth, stencil, depth bias, blend and write masks, and its scissor, from the register words
// the native state keeps (T-0040: each field holds the value of one GPU register, in the setter's encoding). The
// result is in Vulkan's values, the ones NativeXRenderer hands to Vulkan through DiligentCore today: its rules
// (DrawPath::DrawInternal of draw.cpp) on top of the SDK's (util/draw.cpp: the normalized depth control and color
// mask, the preferred face's polygon offset, the scissor). No ReXGlue, NativeXRenderer or DiligentCore code is used.
//
// Left to the steps that bind targets and shaders: the formats and sample counts of the targets, the topology, and
// which targets exist. The caller passes the last of these as a mask.
#pragma once
#include <cstdint>

namespace bf::device {
struct State;
}

namespace bf::render::draw {

// The registers the fixed function state reads, by name. `fixed_registers` fills them from the native state.
struct FixedRegisters {
  uint32_t surface_info = 0;                  // RB_SURFACE_INFO 0x2000
  uint32_t color_info[4] = {};                // RB_COLOR_INFO 0x2001, RB_COLOR1_INFO to RB_COLOR3_INFO 0x2003 to 0x2005
  uint32_t depth_info = 0;                    // RB_DEPTH_INFO 0x2002
  uint32_t screen_scissor[2] = {};            // PA_SC_SCREEN_SCISSOR_TL and _BR 0x200E, 0x200F
  uint32_t window_offset = 0;                 // PA_SC_WINDOW_OFFSET 0x2080
  uint32_t window_scissor[2] = {};            // PA_SC_WINDOW_SCISSOR_TL and _BR 0x2081, 0x2082
  uint32_t color_mask = 0;                    // RB_COLOR_MASK 0x2104
  uint32_t stencil_back = 0;                  // RB_STENCILREFMASK_BF 0x210C
  uint32_t stencil = 0;                       // RB_STENCILREFMASK 0x210D
  uint32_t viewport[6] = {};                  // PA_CL_VPORT_XSCALE to _ZOFFSET 0x210F to 0x2114: x, y, z scale, offset
  uint32_t program_control = 0;               // SQ_PROGRAM_CNTL 0x2180: from the shaders, no setter keeps it
  uint32_t draw_initiator = 0;                // VGT_DRAW_INITIATOR 0x21FC: of the draw part
  uint32_t depth_control = 0;                 // RB_DEPTHCONTROL 0x2200
  uint32_t blend_control[4] = {};             // RB_BLENDCONTROL0 0x2201, RB_BLENDCONTROL1 to 3 0x2209 to 0x220B
  uint32_t color_control = 0;                 // RB_COLORCONTROL 0x2202
  uint32_t clip_control = 0;                  // PA_CL_CLIP_CNTL 0x2204
  uint32_t mode_control = 0;                  // PA_SU_SC_MODE_CNTL 0x2205
  uint32_t vte_control = 0;                   // PA_CL_VTE_CNTL 0x2206
  uint32_t edram_mode = 0;                    // RB_MODECONTROL 0x2208
  uint32_t output_path = 0;                   // VGT_OUTPUT_PATH_CNTL 0x2284
  uint32_t vertex_control = 0;                // PA_SU_VTX_CNTL 0x2302
  uint32_t polygon_offset[4] = {};            // PA_SU_POLY_OFFSET_FRONT_SCALE to _BACK_OFFSET 0x2380 to 0x2383: floats
};

// The native state's words. `program_control` and `draw_initiator` are not in the state: they come from the
// prepared shaders and from the draw part.
FixedRegisters fixed_registers(const bf::device::State& state, uint32_t program_control, uint32_t draw_initiator);

// What the host device can do, and NativeXRenderer's setting native_x_renderer_alpha_to_coverage (D69). The defaults
// are its defaults on a device with both features: "blend" since 0.4.8.1 (N08 of docs/move-0487.md, the menu's
// Transparent edges Smooth), "auto" before.
struct DrawCaps {
  bool wireframe = true;    // fillModeNonSolid
  bool depth_clamp = true;  // depthClamp
  bool alpha_to_coverage_blend_msaa = true;  // a draw with alpha to mask blends by alpha on a surface with MSAA
  bool alpha_to_coverage_blend_one = true;   // and on a surface without
  bool operator==(const DrawCaps&) const = default;
};

// native_x_renderer_alpha_to_coverage into the two switches, as NativeXRenderer's DrawPath::Initialize reads it:
// anything but "dither" blends on surfaces the game multisamples, and only "blend" (the default) blends on the
// others. Null is the default.
void alpha_to_coverage_setting(const char* value, DrawCaps& caps);

// What a draw decides before its targets are bound.
struct Rasterization {
  bool pixel_shader = false;  // the draw runs a pixel shader
  bool polygonal = false;  // triangles, with faces: culling, fill modes and the front or back offsets apply
  bool rasterizes = false;  // false: nothing can come out (no EDRAM mode, multipass export, no pitch, both culled)
  uint32_t depth_control = 0;  // RB_DEPTHCONTROL normalized: all off without depth, z off when it only passes
  uint32_t color_mask = 0;     // 4 bits a target, of the targets the pixel shader writes, missing components set
  bool uses_depth = false;     // depth or stencil on: the draw binds the depth target
};

// `pixel_shader`: the draw runs one (NativeXRenderer drops it without color and depth mode, or when rasterization
// does not need it). `pixel_writes`: the color targets it writes, bit i for target i.
Rasterization rasterization(const FixedRegisters& regs, bool pixel_shader, uint32_t pixel_writes);

// The pipeline's fixed function state, plain bytes in Vulkan's values, compared and hashed as memory.
struct StencilFace {
  uint8_t fail, pass, depth_fail, compare;  // VkStencilOp, VkStencilOp, VkStencilOp, VkCompareOp
};
struct BlendTarget {
  uint8_t enable;                                     // VkBool32
  uint8_t src, dst, op, src_alpha, dst_alpha, op_alpha;  // VkBlendFactor and VkBlendOp
  uint8_t write_mask;                                 // VkColorComponentFlags
};
struct FixedState {
  uint8_t color_targets;  // attachments: the last color target drawn, plus one
  uint8_t depth_target;   // the depth target is bound
  uint8_t cull_mode;      // VkCullModeFlags
  uint8_t front_face;     // VkFrontFace
  uint8_t polygon_mode;   // VkPolygonMode
  uint8_t depth_clamp;    // depthClampEnable
  uint8_t depth_test, depth_write, depth_compare, stencil_test;
  StencilFace front, back;
  uint8_t stencil_compare_mask, stencil_write_mask;
  uint8_t padding[4];
  int32_t depth_bias_constant;  // depthBiasConstantFactor, as an integer
  float depth_bias_slope;       // depthBiasSlopeFactor
  BlendTarget targets[4];
};
static_assert(sizeof(FixedState) == 64, "FixedState has no implicit padding");

// What the draw draws with.
struct FixedDraw {
  FixedState state;
  uint32_t color_mask = 0;        // the normalized mask without the targets that are not bound
  uint8_t stencil_reference = 0;  // dynamic state
};

// `bound`: the targets that exist (bits 0 to 3 the colors, bit 4 the depth). `target_scale`: the larger axis of the
// scale the drawn targets are kept at. False when the draw has no target to draw into (NativeXRenderer's
// no_targets): it is not drawn.
bool fixed_state(const FixedRegisters& regs, const Rasterization& raster, uint32_t bound, float target_scale,
                 const DrawCaps& caps, FixedDraw& out);

// Task T-0264: the state of a draw drawn again with a feature's fragment module (NativeXRenderer's KeepSkinDraw): the
// draw's own state with one color target of `write_mask` (VkColorComponentFlags) and no blending, the depth target
// bound, the depth compared EQUAL and not written, no stencil. The cull, fill, depth clamp and depth bias stay the
// draw's, so its depth comes out the same. The depth test stays on or off as the draw had it (KeepSkinDraw keeps the
// draw's depth enable and changes only the function).
FixedState over_state(const FixedState& drawn, uint8_t write_mask);

// The state of the same draw in a pass that has more targets, so many color targets (the last one, plus one) and a depth
// target or none: the others keep what they hold.
FixedState wide_state(const FixedState& drawn, uint32_t color_targets, bool depth);

// NativeXRenderer's D69: the draw has alpha to mask on, runs a pixel shader, and its surface (with or without MSAA)
// is one the setting blends by the alpha. Its targets that do not blend then blend by the alpha (fixed_state), it has
// no dither, and when it writes depth its alpha test passes from 0.5 (fill_system_constants).
bool alpha_to_coverage_blended(const FixedRegisters& regs, bool pixel_shader, const DrawCaps& caps);

// The scissor in guest pixels (the SDK's GetScissor): the window scissor moved by the window offset, inside the
// screen scissor, clamped to the surface pitch when asked, never negative.
struct Scissor {
  uint32_t offset[2];
  uint32_t extent[2];
};
Scissor scissor(const FixedRegisters& regs, bool clamp_to_surface_pitch = true);

// The host viewport (the SDK's GetHostViewportInfo): integer bounds in host pixels, the depth range, and the scale
// and offset the vertex shader applies to reach the guest's position inside them. The options default to the
// arguments NativeXRenderer passes. Not supported: rounding the depth range to float24 (convert_z_to_float24),
// which NativeXRenderer leaves off.
struct ViewportOptions {
  uint32_t scale_x = 1, scale_y = 1;  // the draw resolution scale
  bool origin_bottom_left = true;
  uint32_t x_max = 16384, y_max = 16384;
  bool allow_reverse_z = true;
  bool full_float24_in_0_to_1 = false;
  bool half_pixel_offset = true;  // the SDK's setting half_pixel_offset
};
struct Viewport {
  uint32_t xy_offset[2];
  uint32_t xy_extent[2];
  float z_min, z_max;
  float ndc_scale[3];
  float ndc_offset[3];
};
// `depth_control` is the normalized one (Rasterization::depth_control).
Viewport viewport(const FixedRegisters& regs, uint32_t depth_control, bool pixel_shader_writes_depth,
                  const ViewportOptions& options = {});

// The SDK's GetD3D10IntegerPolygonOffset: the constant offset in host units for the depth format (1: float24).
int32_t integer_polygon_offset(uint32_t depth_format, float offset);

}  // namespace bf::render::draw
