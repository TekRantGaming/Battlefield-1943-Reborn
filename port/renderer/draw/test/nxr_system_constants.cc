// The reference side of the test of the system constants (task T-0041). Built only by run.py: it includes
// nxr_fill_system_constants.inc, which run.py takes from the NativeXRenderer tree in local/ (draw.cpp's
// DrawPath::FillSystemConstants, and targets.cpp's Fixed16Range and GuestColorRange) into the ignored build folder.
// Never committed. A .cc file and not a .cpp, because the compile check cannot reach that folder.
//
// Written here from reading: the members of DrawPath the function uses (system_constants_, textures_, scale_,
// soft_shadow_) and DrawContext (draw.cpp), as stand ins. The texture stand in answers from the test's table, since
// the host swizzles belong to the texture side.
#include "reference_constants.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <memory>

#include <rex/graphics/pipeline/shader/spirv_translator.h>
#include <rex/graphics/primitive_processor.h>
#include <rex/graphics/register_file.h>
#include <rex/graphics/registers.h>
#include <rex/graphics/util/draw.h>
#include <rex/graphics/xenos.h>
#include <rex/math.h>

namespace rex {
bool bit_scan_forward(uint32_t v, uint32_t* out) {
  if (!v) return false;
  *out = uint32_t(__builtin_ctz(v));
  return true;
}
}  // namespace rex
namespace rex::graphics {
RegisterFile::RegisterFile() { std::memset(values, 0, sizeof(values)); }
}  // namespace rex::graphics

namespace native_x_renderer {

namespace rg = rex::graphics;
namespace xenos = rex::graphics::xenos;
namespace reg = rex::graphics::reg;
namespace draw_util = rex::graphics::draw_util;
using Translator = rg::SpirvShaderTranslator;

struct DrawContext {
  const rg::RegisterFile* regs;
  const rg::PrimitiveProcessor::ProcessingResult* primitives;
  const draw_util::ViewportInfo* viewport;
  bool polygonal;
  uint32_t used_texture_mask;
  bool alpha_to_coverage_blended;
  bool depth_write;
};

struct TexturesStandIn {
  const ref::SystemTextures* table = nullptr;
  void HostSwizzle(uint32_t fetch_constant, const xenos::xe_gpu_texture_fetch_t&, uint32_t& swizzle, uint8_t& signs) {
    swizzle = table->swizzle[fetch_constant];
    signs = table->signs[fetch_constant];
  }
  bool IsResolved(uint32_t fetch_constant, const xenos::xe_gpu_texture_fetch_t&) {
    return (table->resolved >> fetch_constant) & 1;
  }
};

struct RenderScale {
  bool on = false;
  bool scaled() const { return on; }
};

class DrawPath {
 public:
  void FillSystemConstants(const DrawContext& draw);
  Translator::SystemConstants system_constants_{};
  TexturesStandIn* textures_ = nullptr;
  RenderScale scale_;
  float soft_shadow_[4][4] = {};
};

#include "nxr_fill_system_constants.inc"

}  // namespace native_x_renderer

namespace ref {

size_t system_constants_size() { return sizeof(native_x_renderer::Translator::SystemConstants); }

size_t system_constants_offset(const char* name) {
  using Constants = native_x_renderer::Translator::SystemConstants;
#define PLACE(member) \
  if (!std::strcmp(name, #member)) return offsetof(Constants, member)
  PLACE(flags);
  PLACE(vertex_index_load_address);
  PLACE(vertex_index_endian);
  PLACE(line_loop_closing_index);
  PLACE(vertex_base_index);
  PLACE(vertex_index_reset);
  PLACE(compute_memexport_vertex_count);
  PLACE(user_clip_planes);
  PLACE(ndc_scale);
  PLACE(point_vertex_diameter_min);
  PLACE(ndc_offset);
  PLACE(point_vertex_diameter_max);
  PLACE(point_constant_diameter);
  PLACE(point_screen_diameter_to_ndc_radius);
  PLACE(textures_resolution_scaled);
  PLACE(texture_swizzled_signs);
  PLACE(texture_swizzles);
  PLACE(alpha_test_reference);
  PLACE(alpha_to_mask);
  PLACE(edram_32bpp_tile_pitch_dwords_scaled);
  PLACE(edram_depth_base_dwords_scaled);
  PLACE(color_exp_bias);
  PLACE(edram_poly_offset_front_scale);
  PLACE(edram_poly_offset_back_scale);
  PLACE(edram_poly_offset_front_offset);
  PLACE(edram_poly_offset_back_offset);
  PLACE(edram_stencil_front);
  PLACE(edram_stencil_back);
  PLACE(edram_rt_base_dwords_scaled);
  PLACE(edram_rt_format_flags);
  PLACE(edram_rt_blend_factors_ops);
  PLACE(edram_rt_keep_mask);
  PLACE(edram_rt_clamp);
  PLACE(edram_blend_constant);
  PLACE(vertex_index_min);
  PLACE(vertex_index_max);
  PLACE(tessellation_factor_range_min);
  PLACE(tessellation_factor_range_max);
  PLACE(soft_shadow);
#undef PLACE
  return SIZE_MAX;
}

void system_constants(const std::vector<ConstantWrite>& writes, const SystemPrimitives& primitives,
                      const SystemViewport& viewport, const SystemTextures& textures, const SystemDrawArgs& args,
                      uint8_t* constants) {
  namespace rg = rex::graphics;
  using PP = rg::PrimitiveProcessor;
  auto file = std::make_unique<rg::RegisterFile>();
  rg::RegisterFile& regs = *file;
  for (const ConstantWrite& w : writes) regs[w.reg] = w.value;

  PP::ProcessingResult result{};
  result.index_buffer_type = PP::ProcessedIndexBufferType(primitives.index_buffer_type);
  result.host_vertex_shader_type = rg::Shader::HostVertexShaderType(primitives.host_vertex_shader_type);
  result.host_primitive_reset_enabled = primitives.reset;
  result.guest_index_base = primitives.guest_index_base;
  result.host_shader_index_endian = rg::xenos::Endian(primitives.endian);
  result.line_loop_closing_index = primitives.line_loop_closing_index;

  rg::draw_util::ViewportInfo info{};
  for (uint32_t i = 0; i < 2; ++i) info.xy_extent[i] = viewport.xy_extent[i];
  for (uint32_t i = 0; i < 3; ++i) {
    info.ndc_scale[i] = viewport.ndc_scale[i];
    info.ndc_offset[i] = viewport.ndc_offset[i];
  }

  static native_x_renderer::DrawPath path;
  static native_x_renderer::TexturesStandIn stand_in;
  stand_in.table = &textures;
  path.textures_ = &stand_in;
  path.scale_.on = args.scaled;
  std::memcpy(path.soft_shadow_, args.soft_shadow, sizeof(path.soft_shadow_));
  std::memcpy(&path.system_constants_, constants, sizeof(path.system_constants_));
  native_x_renderer::DrawContext draw{&regs, &result, &info, args.polygonal, textures.used,
                                      args.alpha_to_coverage_blended, args.depth_write};
  path.FillSystemConstants(draw);
  std::memcpy(constants, &path.system_constants_, sizeof(path.system_constants_));
}

bool guest_color_range(uint32_t format, float range[4]) { return native_x_renderer::GuestColorRange(format, range); }

}  // namespace ref
