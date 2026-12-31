// The interface between the test of the fixed function state (test_pipeline_state.cpp, our side) and its reference
// (sdk_pipeline_state.cpp, built from the SDK in local/). Plain types only, so neither side sees the other's headers.
#pragma once
#include <cstdint>
#include <vector>

namespace ref {

struct RegisterWrite {
  uint32_t reg, value;
};

struct PipelineCaps {
  bool wireframe, depth_clamp, alpha_to_coverage_msaa, alpha_to_coverage_one;
};

// What Vulkan gets, as DiligentCore's Vulkan backend would fill its create info from NativeXRenderer's state.
struct PipelineResult {
  bool polygonal, rasterizes;
  uint32_t depth_control, color_mask;  // normalized
  bool draws;                          // false: no target (no_targets)
  uint32_t final_color_mask;           // without the targets not bound
  uint32_t attachments;
  bool depth_target;
  uint32_t cull_mode, front_face, polygon_mode, depth_clamp;
  uint32_t depth_test, depth_write, depth_compare, stencil_test;
  uint32_t front[4], back[4];  // failOp, passOp, depthFailOp, compareOp
  uint32_t compare_mask, write_mask, reference;
  float depth_bias_constant, depth_bias_slope;
  bool depth_bias_enable;
  struct Target {
    uint32_t enable, src, dst, op, src_alpha, dst_alpha, op_alpha, write_mask;
  } targets[4];
  uint32_t scissor[4];  // x, y, width, height
  // GetHostViewportInfo.
  uint32_t viewport_offset[2], viewport_extent[2];
  float z_min, z_max, ndc_scale[3], ndc_offset[3];
};

// The arguments of GetHostViewportInfo that NativeXRenderer fixes (1, 1, true, 16384, 16384, true, false, false).
struct ViewportArgs {
  uint32_t scale_x, scale_y;
  bool origin_bottom_left;
  uint32_t x_max, y_max;
  bool allow_reverse_z, full_float24_in_0_to_1, pixel_shader_writes_depth;
};

// The registers are applied in order to a cleared register file.
void pipeline(const std::vector<RegisterWrite>& writes, bool pixel_shader, uint32_t pixel_writes, uint32_t bound,
              float target_scale, const PipelineCaps& caps, const ViewportArgs& viewport, PipelineResult& out);
int32_t integer_offset(uint32_t depth_format, float offset);

}  // namespace ref
