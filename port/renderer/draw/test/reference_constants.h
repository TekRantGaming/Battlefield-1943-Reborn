// The interface between the test of the constants (test_constants.cpp, our side) and its reference
// (nxr_system_constants.cc: NativeXRenderer's own FillSystemConstants and GuestColorRange, taken by run.py from the
// NativeXRenderer tree in local/ and built with the SDK's headers). Plain types only, so neither side sees the other's
// headers.
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace ref {

struct ConstantWrite {
  uint32_t reg, value;
};

// What FillSystemConstants reads of the SDK's PrimitiveProcessor::ProcessingResult.
struct SystemPrimitives {
  uint32_t index_buffer_type;        // ProcessedIndexBufferType
  uint32_t host_vertex_shader_type;  // Shader::HostVertexShaderType
  bool reset;                        // host_primitive_reset_enabled
  uint32_t guest_index_base;
  uint32_t endian;                   // host_shader_index_endian
  uint32_t line_loop_closing_index;
};

// What it reads of draw_util::ViewportInfo.
struct SystemViewport {
  uint32_t xy_extent[2];
  float ndc_scale[3], ndc_offset[3];
};

// What NativeXRenderer's Textures::HostSwizzle and IsResolved answer for each fetch constant.
struct SystemTextures {
  uint32_t used;
  uint32_t swizzle[32];
  uint8_t signs[32];
  uint32_t resolved;
};

struct SystemDrawArgs {
  bool polygonal, alpha_to_coverage_blended, depth_write;
  bool scaled;  // RenderScale::scaled()
  float soft_shadow[16];
};

// The size of the SDK's SpirvShaderTranslator::SystemConstants.
size_t system_constants_size();
// The place of a member of it, by its name. SIZE_MAX: it has none of that name.
size_t system_constants_offset(const char* name);
// The registers are applied in order to a cleared register file. `constants` holds the member system_constants_
// before the call (system_constants_size() bytes) and gets it after.
void system_constants(const std::vector<ConstantWrite>& writes, const SystemPrimitives& primitives,
                      const SystemViewport& viewport, const SystemTextures& textures, const SystemDrawArgs& args,
                      uint8_t* constants);
// NativeXRenderer's GuestColorRange.
bool guest_color_range(uint32_t format, float range[4]);

}  // namespace ref
