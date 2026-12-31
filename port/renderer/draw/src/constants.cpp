// The constants of a host draw (task T-0041). constants.h says what they are and where the rules come from.
// test/run.py checks the system constants against NativeXRenderer's own FillSystemConstants, built from local/.
#include "constants.h"

#include <emmintrin.h>

#include <bit>
#include <cstring>

#include "../../device/src/state.h"
#include "../../shaders/matched.h"

namespace bf::render::draw {

namespace {

uint32_t bits(uint32_t value, uint32_t shift, uint32_t count) { return (value >> shift) & ((1u << count) - 1); }

float as_float(uint32_t value) { return std::bit_cast<float>(value); }

// CompareFunction.
constexpr uint32_t kGreater = 4, kGreaterEqual = 6, kAlways = 7;
// ColorRenderTargetFormat.
constexpr uint32_t kColorGamma = 1;
// PrimitiveType of VGT_DRAW_INITIATOR.
constexpr uint32_t kPointList = 0x01, kLineList = 0x02, kLineStrip = 0x03, kLineLoop = 0x0C, kLinePatch = 0x10,
                   k2DLineStrip = 0x15;
// VGT_OUTPUT_PATH_CNTL path_select.
constexpr uint32_t kTessellationEnable = 1;

// The bits of the flags that the draw's indices give.
constexpr uint32_t kIndexFlags = 1u << kSysIndexLoad | 1u << kSysIndexLoad32 | 1u << kSysIndexReset;

// The word set to `value`, and whether it held another.
template <typename T>
bool put(T& word, T value) {
  const bool other = word != value;
  word = value;
  return other;
}

// The SDK's draw_util::IsPrimitiveLine.
bool primitive_line(const SystemRegisters& regs) {
  const uint32_t type = bits(regs.draw_initiator, 0, 6);
  if (bits(regs.output_path, 0, 2) == kTessellationEnable && type == kLinePatch) return true;
  return type == kLineList || type == kLineStrip || type == kLineLoop || type == k2DLineStrip;
}

}  // namespace

SystemRegisters system_registers(const bf::device::State& s, uint32_t draw_initiator, uint32_t index_offset) {
  // The places of the fields in the XDK's device, which give their registers (docs/renderer-draw.md).
  static_assert(decltype(s.blend.alpha_reference)::kOffset == 10500 &&
                decltype(s.geometry.maximum_index)::kOffset == 10444 &&
                decltype(s.geometry.minimum_index)::kOffset == 10448 &&
                decltype(s.geometry.restart_index)::kOffset == 10456 &&
                decltype(s.raster.point_size)::kOffset == 10596 && decltype(s.raster.point_limits)::kOffset == 10600 &&
                decltype(s.tessellation.output_path)::kOffset == 10612 &&
                decltype(s.tessellation.maximum)::kOffset == 10620 &&
                decltype(s.tessellation.minimum)::kOffset == 10624 &&
                decltype(s.raster.transform_control)::kOffset == 10572 &&
                decltype(s.blend.color_control)::kOffset == 10556);
  SystemRegisters r;
  r.draw_initiator = draw_initiator;
  r.index_offset = index_offset;
  r.output_path = s.tessellation.output_path.value;
  r.vte_control = s.raster.transform_control.value;
  r.color_control = s.blend.color_control.value;
  r.surface_info = s.targets.surface_info.value;
  r.color_info[0] = s.targets.info.value[0];
  r.depth_info = s.targets.info.value[1];
  r.color_info[1] = s.targets.info.value[2];
  r.color_info[2] = s.targets.info.value[3];
  r.color_info[3] = s.targets.info.value[4];
  r.alpha_reference = s.blend.alpha_reference.value;
  r.reset_index = s.geometry.restart_index.value;
  r.max_index = s.geometry.maximum_index.value;
  r.min_index = s.geometry.minimum_index.value;
  r.tess_max = s.tessellation.maximum.value;
  r.tess_min = s.tessellation.minimum.value;
  r.point_size = s.raster.point_size.value;
  r.point_minmax = s.raster.point_limits.value;
  return r;
}

bool guest_color_range(uint32_t format, float range[4]) {
  auto set = [&](float color_low, float alpha_low, float color_high, float alpha_high) {
    range[0] = color_low, range[1] = alpha_low, range[2] = color_high, range[3] = alpha_high;
    return true;
  };
  // By the storage format: 2_10_10_10 as 10_10_10_10 is 2_10_10_10, 2_10_10_10 float as 16_16_16_16 is 2_10_10_10
  // float.
  switch (format) {
    case 3:   // k_2_10_10_10_FLOAT
    case 12:  // k_2_10_10_10_FLOAT_AS_16_16_16_16
      return set(0.0f, 0.0f, 31.875f, 1.0f);
    case 4:  // k_16_16
    case 5:  // k_16_16_16_16
      return set(-32.0f, -32.0f, 32.0f, 32.0f);
    case 6:  // k_16_16_FLOAT
    case 7:  // k_16_16_16_16_FLOAT
      return set(-65504.0f, -65504.0f, 65504.0f, 65504.0f);
    default:
      return false;  // normalized formats clamp on the host too; 32 bit floats are floats on both
  }
}

void fill_system_constants(const SystemRegisters& regs, const SystemDraw& draw, const TextureConstants& textures,
                           const SystemOptions& options, SystemConstants& c) {
  fill_system_state(regs, draw, options, c);
  fill_system_textures(textures, options, c);
  fill_system_indices(regs, *draw.primitives, c);
}

bool fill_system_indices(const SystemRegisters& regs, const HostDraw& primitives, SystemConstants& c) {
  uint32_t flags = c.flags & ~kIndexFlags;
  if (primitives.source == IndexSource::kBuiltinForGuest || primitives.source == IndexSource::kGuest ||
      primitives.source == IndexSource::kConverted) {
    flags |= 1u << kSysIndexLoad;
    // The index size of the draw initiator, not the host draw's format.
    if (bits(regs.draw_initiator, 11, 1)) flags |= 1u << kSysIndexLoad32;
    if (primitives.reset && primitives.vertex_shader != VertexShaderType::kPointListAsTriangleStrip &&
        primitives.vertex_shader != VertexShaderType::kRectangleListAsTriangleStrip) {
      flags |= 1u << kSysIndexReset;
    }
  }
  bool changed = put(c.flags, flags);
  if (flags & (1u << kSysIndexLoad)) changed |= put(c.vertex_index_load_address, primitives.guest_base);
  changed |= put(c.vertex_index_reset, (flags & (1u << kSysIndexReset)) ? bits(regs.reset_index, 0, 24) : 0);
  changed |= put(c.vertex_index_endian, uint32_t(primitives.shader_endian));
  changed |= put(c.line_loop_closing_index, primitives.line_loop_closing_index);
  changed |= put(c.vertex_base_index, int32_t(regs.index_offset));
  return changed;
}

bool fill_system_textures(const TextureConstants& textures, const SystemOptions& options, SystemConstants& c) {
  bool changed = false;
  // The signs and swizzles of the textures used; the others keep theirs.
  for (uint32_t used = textures.used; used; used &= used - 1) {
    const uint32_t index = uint32_t(std::countr_zero(used));
    uint32_t& signs_word = c.texture_swizzled_signs[index >> 2];
    const uint32_t signs_shift = 8 * (index & 3);
    changed |= put(signs_word, (signs_word & ~(0xFFu << signs_shift)) | (uint32_t(textures.signs[index]) << signs_shift));
    uint32_t& swizzle_word = c.texture_swizzles[index >> 1];
    const uint32_t swizzle_shift = 12 * (index & 1);
    changed |= put(swizzle_word,
                   (swizzle_word & ~(0xFFFu << swizzle_shift)) | (uint32_t(textures.swizzle[index]) << swizzle_shift));
  }
  // Resolve results are at the render scale: the shaders revert it in texel offsets and weights (NativeXRenderer's
  // D37).
  changed |= put(c.textures_resolution_scaled,
                 options.resolution_scaled ? textures.resolution_scaled & textures.used : 0u);
  return changed;
}

void fill_system_state(const SystemRegisters& regs, const SystemDraw& draw, const SystemOptions& options,
                       SystemConstants& c) {
  const Viewport& viewport = *draw.viewport;

  uint32_t flags = c.flags & kIndexFlags;
  if (bits(regs.vte_control, 8, 1)) flags |= 1u << kSysXYDividedByW;
  if (bits(regs.vte_control, 9, 1)) flags |= 1u << kSysZDividedByW;
  if (bits(regs.vte_control, 10, 1)) flags |= 1u << kSysWNotReciprocal;
  if (draw.polygonal) flags |= 1u << kSysPrimitivePolygonal;
  if (primitive_line(regs)) flags |= 1u << kSysPrimitiveLine;
  flags |= bits(regs.surface_info, 16, 2) << kSysMsaaSamples;
  if (bits(regs.depth_info, 16, 1)) flags |= 1u << kSysDepthFloat24;  // kD24FS8

  const uint32_t color_control = regs.color_control;
  uint32_t alpha_test = bits(color_control, 3, 1) ? bits(color_control, 0, 3) : kAlways;
  float alpha_reference = as_float(regs.alpha_reference);
  if (draw.alpha_to_coverage_blended && draw.depth_write) {
    // D69: depth where the alpha is at least 0.5, or where the game's own test is stricter. std::max as NativeXRenderer
    // writes it: a NaN reference stays NaN.
    if (alpha_test == kAlways) {
      alpha_test = kGreaterEqual;
      alpha_reference = 0.5f;
    } else if (alpha_test == kGreater || alpha_test == kGreaterEqual) {
      alpha_reference = alpha_reference < 0.5f ? 0.5f : alpha_reference;
    }
  }
  flags |= alpha_test << kSysAlphaPass;
  // Gamma targets are 8 bit on the host (targets.cpp): the shader writes gamma encoded values.
  for (uint32_t i = 0; i < 4; ++i) {
    if (bits(regs.color_info[i], 16, 4) == kColorGamma) flags |= 1u << (kSysConvertColor0ToGamma + i);
  }
  c.flags = flags;

  c.param_gen_reduced_scale_inv[0] = 1.0f / draw.pixel_scale[0];
  c.param_gen_reduced_scale_inv[1] = 1.0f / draw.pixel_scale[1];
  for (uint32_t i = 0; i < 2; ++i) {
    c.texture_scale[i] = options.texture_scale[i];
    c.param_gen_reduced_scale_inv[2 + i] = 1.0f / options.texture_scale[i];
  }

  c.compute_memexport_vertex_count = 0;
  c.vertex_index_min = regs.min_index;
  c.vertex_index_max = regs.max_index;

  // User clip planes: none (the modification says 0 planes). The words are left as they are.

  for (uint32_t i = 0; i < 3; ++i) {
    c.ndc_scale[i] = viewport.ndc_scale[i];
    c.ndc_offset[i] = viewport.ndc_offset[i];
  }

  if (bits(regs.draw_initiator, 0, 6) == kPointList) {
    c.point_vertex_diameter_min = float(bits(regs.point_minmax, 0, 16)) * (2.0f / 16.0f);
    c.point_vertex_diameter_max = float(bits(regs.point_minmax, 16, 16)) * (2.0f / 16.0f);
    c.point_constant_diameter[0] = float(bits(regs.point_size, 16, 16)) * (2.0f / 16.0f);  // width
    c.point_constant_diameter[1] = float(bits(regs.point_size, 0, 16)) * (2.0f / 16.0f);   // height
    c.point_screen_diameter_to_ndc_radius[0] = 1.0f / float(viewport.xy_extent[0] > 1 ? viewport.xy_extent[0] : 1);
    c.point_screen_diameter_to_ndc_radius[1] = 1.0f / float(viewport.xy_extent[1] > 1 ? viewport.xy_extent[1] : 1);
  }

  c.alpha_test_reference = alpha_reference;
  c.alpha_to_mask =
      bits(color_control, 4, 1) && !draw.alpha_to_coverage_blended ? (color_control >> 24) | (1u << 8) : 0;

  // The color exponent bias as a float's bits: 2 to the bias. A target whose host format is wider than the guest's
  // gets its bias negative, which has the shader clamp the color to the guest's range (D139).
  for (uint32_t i = 0; i < 4; ++i) {
    const int32_t bias = int32_t(bits(regs.color_info[i], 20, 6) << 26) >> 26;
    uint32_t value = 0x3F800000u + (uint32_t(bias) << 23);
    float range[4];
    if (options.guest_color_range && guest_color_range(bits(regs.color_info[i], 16, 4), range)) {
      value |= 0x80000000u;
      std::memcpy(c.edram_rt_clamp[i], range, sizeof(range));
    }
    std::memcpy(&c.color_exp_bias[i], &value, sizeof(value));
  }
  // D197: the soft shadows' numbers (0 with them off: the game's own filter). D258: not on the game's alpha tested
  // draws, unless asked for.
  if (bits(color_control, 3, 1) && !options.soft_shadow_alpha_tested) {
    std::memset(c.soft_shadow, 0, sizeof(c.soft_shadow));
  } else {
    std::memcpy(c.soft_shadow, options.soft_shadow, sizeof(c.soft_shadow));
  }
}

namespace {

// The components of a vector that are not below: a number's bits without its sign grow with it, and those of infinity
// and of what is no number lie above them all.
inline uint8_t large_of(const uint32_t* vector) {
  const __m128i size = _mm_and_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(vector)), _mm_set1_epi32(0x7FFFFFFF));
  return uint8_t(_mm_movemask_ps(
      _mm_castsi128_ps(_mm_cmpgt_epi32(size, _mm_set1_epi32(int(bf_shaders::kSmallConstantBits - 1))))));
}

}  // namespace

void large_constants(const uint32_t* packed, uint32_t vectors, uint8_t* large) {
  for (uint32_t i = 0; i < vectors; ++i) large[i] = large_of(packed + 4 * i);
}

bool small_constants(const uint8_t* large, const std::vector<uint8_t>& reads, uint32_t vectors) {
  if (reads.size() < vectors || reads.size() % 8) return false;
  uint64_t over = 0;
  for (uint32_t i = 0; i < vectors; i += 8) {
    uint64_t a, b;
    std::memcpy(&a, large + i, 8);
    std::memcpy(&b, reads.data() + i, 8);
    over |= a & b;
  }
  return !over;
}

uint32_t pack_float_constants(const bf_shaders::ShaderAnalysis& analysis, const uint32_t* constants, uint32_t* out,
                              uint8_t* large) {
  // Runs of constants at a time, as NativeXRenderer copies them (D100); the order of the bitmap's bits is the order of
  // the packed entries.
  uint32_t written = 0;
  for (uint32_t block = 0; block < 4; ++block) {
    uint64_t left = analysis.float_bitmap[block];
    while (left) {
      const uint32_t start = uint32_t(std::countr_zero(left));
      const uint32_t count = uint32_t(std::countr_zero(~(left >> start)));
      left &= count >= 64 ? 0 : ~(((uint64_t(1) << count) - 1) << start);
      // Vector by vector: most runs are a matrix or two, for which a call of memcpy costs more than the copy.
      const uint32_t* from = constants + 4 * (64 * block + start);
      for (uint32_t i = 0; i < count; ++i, from += 4) {
        std::memcpy(out + 4 * (written + i), from, 16);
        if (large) large[written + i] = large_of(from);
      }
      written += count;
    }
  }
  return written;
}

void bool_loop_constants(const bf::device::State& state, uint32_t out[kBoolLoopWords]) {
  static_assert(sizeof(state.sent.bool_loop) == 4 * kBoolLoopWords);
  std::memcpy(out, state.sent.bool_loop.data(), 4 * kBoolLoopWords);
}

void fetch_constants(const bf::device::State& state, uint32_t out[kFetchWords]) {
  static_assert(sizeof(state.sent.fetch) == 4 * kFetchWords);
  std::memcpy(out, state.sent.fetch.data(), 4 * kFetchWords);
}

}  // namespace bf::render::draw
