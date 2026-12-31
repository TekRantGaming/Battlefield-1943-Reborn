// Our own translator of the game's shaders: see translator.h.

#include "translator.h"

#include "translation.h"

namespace bf_shaders::translate {

bool Translator::Supports(const TranslatorConfig& c, std::string* error) {
  const TranslatorFeatures& f = c.features;
  const char* problem = nullptr;
  if (c.format != kSdkConfigFormat && c.format != kConfigFormat) {
    problem = "a format of the configuration other than 3 (Reborn 0.4.8.12) and 4 (ours)";
  } else if (f.spirv_version < kSpirv10 || f.spirv_version > kSpirv15) {
    problem = "a SPIR-V version other than 1.0 to 1.5";
  } else if (!f.full_draw_index_uint32) {
    problem = "a device without 32 bit vertex indices";
  } else if (f.fragment_shader_sample_interlock || c.edram_fragment_shader_interlock) {
    problem = "the EDRAM in the shader";
  } else if (f.vertex_pipeline_stores_and_atomics || f.fragment_stores_and_atomics) {
    problem = "memory export";
  } else if (f.cull_distance || f.image_view_format_swizzle || f.denorm_flush_to_zero_float32 ||
             f.rounding_mode_rte_float32 || f.demote_to_helper_invocation || f.sample_rate_shading) {
    problem = "a feature of the device our renderer never names (ConfigFor)";
  } else if (c.zero_products == ZeroProducts::kNative && !f.signed_zero_inf_nan_preserve_float32) {
    problem = "native products on a device that does not keep the sign of zero, infinity and NaN";
  }
  if (problem && error) *error = std::string("the translator does not make shaders for: ") + problem;
  return !problem;
}

bool Translator::translate(const Program& program, uint64_t modification, bool quad_predication,
                           std::vector<uint32_t>& spirv, std::string* error) const {
  Translation translation(config_, program, modification, quad_predication);
  if (!translation.supported(error)) return false;
  spirv = translation.run();
  return true;
}

}  // namespace bf_shaders::translate
