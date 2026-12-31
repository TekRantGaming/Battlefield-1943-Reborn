// The constants of a host draw (task T-0041, item 4 of docs/renderer-draw.md "What is left"): what the five uniform
// buffers of set 1 hold for the translated shaders of T-0043's set.
//
// The buffers and their layout are the SDK's SpirvShaderTranslator's (its ConstantBuffer enum and SystemConstants
// struct, in the copy of the SDK T-0043's set was translated with, which has NativeXRenderer's soft shadow rows):
//   binding 0  the system constants (SystemConstants below), filled for each draw
//   binding 1  the vertex shader's float constants, packed by its float bitmap
//   binding 2  the pixel shader's float constants, the same
//   binding 3  the bool and loop constants: 8 words of bools, then 32 words of loops, as the registers hold them
//   binding 4  the fetch constants: 32 slots of 6 words, as the registers hold them
// The values come from the native state of T-0040 (`State::sent` and the register words) and from each shader's
// analysis record of T-0169. What the system constants get is NativeXRenderer's FillSystemConstants (draw.cpp), with
// its rules: D69 (alpha to coverage on targets of one sample) and D139 (the guest's color range).
//
// Left to the texture side: the host swizzle and signs of each texture and which ones are resolve results at the
// render scale. They come in as `TextureConstants`.
//
// Plain C++20 with the standard library. Nothing of ReXGlue, NativeXRenderer or DiligentCore.
#pragma once
#include <cstddef>
#include <cstdint>

#include "../../shaders/analysis.h"
#include "pipeline_state.h"
#include "primitives.h"

namespace bf::device {
struct State;
}

namespace bf::render::draw {

// The bits of SystemConstants::flags (the SDK's kSysFlag_ shifts). Only those a draw of ours sets.
enum : uint32_t {
  kSysIndexLoad = 1,           // kSysFlag_ComputeOrPrimitiveVertexIndexLoad
  kSysIndexLoad32 = 2,         // kSysFlag_ComputeOrPrimitiveVertexIndexLoad32Bit
  kSysIndexReset = 3,          // kSysFlag_ComputeOrPrimitiveVertexIndexReset
  kSysXYDividedByW = 8,
  kSysZDividedByW = 9,
  kSysWNotReciprocal = 10,
  kSysPrimitivePolygonal = 11,
  kSysPrimitiveLine = 12,
  kSysMsaaSamples = 13,        // two bits
  kSysDepthFloat24 = 15,
  kSysAlphaPass = 16,          // three bits: the compare function of the alpha test
  kSysConvertColor0ToGamma = 19,  // and 20 to 22 for targets 1 to 3
};

// The translator's XeSystemConstants (shaders/translate/translation.cpp), byte for byte: the SDK's members, eight of them
// in other places, so that every Vulkan device reads the block (shaders/translator_config.h, format 4). The test
// compares each member with the SDK's, and its name and offset with the translations of a set.
struct SystemConstants {
  uint32_t flags;
  uint32_t vertex_index_load_address;
  uint32_t vertex_index_endian;
  uint32_t line_loop_closing_index;
  int32_t vertex_base_index;
  uint32_t vertex_index_reset;
  uint32_t compute_memexport_vertex_count;
  uint32_t textures_resolution_scaled;
  float user_clip_planes[6][4];

  float ndc_scale[3];
  float point_vertex_diameter_min;
  float ndc_offset[3];
  float point_vertex_diameter_max;
  float point_constant_diameter[2];
  float point_screen_diameter_to_ndc_radius[2];
  uint32_t texture_swizzled_signs[8];
  uint32_t texture_swizzles[16];

  float alpha_test_reference;
  uint32_t alpha_to_mask;
  uint32_t edram_32bpp_tile_pitch_dwords_scaled;
  uint32_t edram_depth_base_dwords_scaled;
  float color_exp_bias[4];
  float edram_poly_offset_front_scale;
  float edram_poly_offset_back_scale;
  float edram_poly_offset_front_offset;
  float edram_poly_offset_back_offset;
  uint32_t edram_stencil_front[2];
  uint32_t edram_stencil_back[2];
  uint32_t edram_rt_base_dwords_scaled[4];
  uint32_t edram_rt_format_flags[4];
  uint32_t edram_rt_blend_factors_ops[4];
  uint32_t edram_rt_keep_mask[4][2];
  float edram_rt_clamp[4][4];
  float edram_blend_constant[4];

  uint32_t vertex_index_min;
  uint32_t vertex_index_max;
  float texture_scale[2];  // host texels to a guest one of what the game drew (TranslatorConfig::scale_sent). In the
                           // SDK's block the two tessellation factors lie here, which no shader of the game reads.

  float soft_shadow[4][4];
  float param_gen_reduced_scale_inv[4];  // 1 over the scale of the draw's target, and 1 over texture_scale
};
static_assert(offsetof(SystemConstants, textures_resolution_scaled) == 28 &&
                  offsetof(SystemConstants, user_clip_planes) == 32 && offsetof(SystemConstants, ndc_scale) == 128 &&
                  offsetof(SystemConstants, ndc_offset) == 144 &&
                  offsetof(SystemConstants, point_constant_diameter) == 160 &&
                  offsetof(SystemConstants, texture_swizzled_signs) == 176 &&
                  offsetof(SystemConstants, texture_swizzles) == 208 &&
                  offsetof(SystemConstants, edram_rt_clamp) == 416 && offsetof(SystemConstants, soft_shadow) == 512 &&
                  offsetof(SystemConstants, texture_scale) == 504 &&
                  offsetof(SystemConstants, param_gen_reduced_scale_inv) == 576 && sizeof(SystemConstants) == 592,
              "the translator's layout");

// The registers the system constants read, by name. `system_registers` fills them from the native state.
struct SystemRegisters {
  uint32_t draw_initiator = 0;   // VGT_DRAW_INITIATOR 0x21FC: of the draw part
  uint32_t index_offset = 0;     // VGT_INDX_OFFSET 0x2102: of the draw part
  uint32_t output_path = 0;      // VGT_OUTPUT_PATH_CNTL 0x2284
  uint32_t vte_control = 0;      // PA_CL_VTE_CNTL 0x2206
  uint32_t color_control = 0;    // RB_COLORCONTROL 0x2202
  uint32_t surface_info = 0;     // RB_SURFACE_INFO 0x2000
  uint32_t depth_info = 0;       // RB_DEPTH_INFO 0x2002
  uint32_t color_info[4] = {};   // RB_COLOR_INFO 0x2001, RB_COLOR1_INFO to RB_COLOR3_INFO 0x2003 to 0x2005
  uint32_t alpha_reference = 0;  // RB_ALPHA_REF 0x210E: a float
  uint32_t reset_index = 0;      // VGT_MULTI_PRIM_IB_RESET_INDX 0x2103
  uint32_t max_index = 0;        // VGT_MAX_VTX_INDX 0x2100
  uint32_t min_index = 0;        // VGT_MIN_VTX_INDX 0x2101
  uint32_t tess_max = 0;         // VGT_HOS_MAX_TESS_LEVEL 0x2286: a float
  uint32_t tess_min = 0;         // VGT_HOS_MIN_TESS_LEVEL 0x2287: a float
  uint32_t point_size = 0;       // PA_SU_POINT_SIZE 0x2280
  uint32_t point_minmax = 0;     // PA_SU_POINT_MINMAX 0x2281
};

// The native state's words. `draw_initiator` and `index_offset` are not in the state: they come from the draw part
// (draw_call.h).
SystemRegisters system_registers(const bf::device::State& state, uint32_t draw_initiator, uint32_t index_offset);

// What the textures of a draw give the system constants (NativeXRenderer's Textures::HostSwizzle and IsResolved).
struct TextureConstants {
  uint32_t used = 0;               // the fetch constants the draw's shaders sample, bit i for constant i
  uint16_t swizzle[32] = {};       // 12 bits each: the swizzle the shader applies (guest and host swizzle together)
  uint8_t signs[32] = {};          // the signs after the swizzle, two bits a component
  uint32_t resolution_scaled = 0;  // of the used ones, those that are resolve results kept at the render scale
};

// What a draw has worked out before its constants.
struct SystemDraw {
  const HostDraw* primitives = nullptr;  // Primitives::process
  const Viewport* viewport = nullptr;    // viewport()
  bool polygonal = false;                // Rasterization::polygonal
  bool alpha_to_coverage_blended = false;  // alpha_to_coverage_blended() (D69)
  float pixel_scale[2] = {1.0f, 1.0f};     // host pixels to a guest one, for a pixel shader with param_gen_reduced
  bool depth_write = false;              // the pipeline tests and writes depth: FixedState depth_test and depth_write
};

// NativeXRenderer's settings that change the system constants.
struct SystemOptions {
  bool guest_color_range = true;   // D139 (NXR_D139, on unless "0"): clamp to the guest format's range
  bool resolution_scaled = false;  // the render scale is not 1: textures_resolution_scaled is filled
  float texture_scale[2] = {1.0f, 1.0f};  // the scale of the textures it names, at least 1
  float soft_shadow[4][4] = {};    // D197: 0 with soft shadows off
  // D258 (0.4.8.7, native_x_renderer_soft_shadows_alpha_tested, on but on macOS): the soft shadows also on the draws
  // with the game's alpha test. Off: those draws get 0 (the game's own edge).
  bool soft_shadow_alpha_tested = true;
};

// Updates `c` for one draw. `c` is kept from draw to draw, as NativeXRenderer keeps its member: what a draw does not
// set keeps its last value (the index load address without an index load, the point sizes of other types, the
// swizzles of unused textures, the clamps of formats without a range, the clip planes and the EDRAM words).
void fill_system_constants(const SystemRegisters& regs, const SystemDraw& draw, const TextureConstants& textures,
                           const SystemOptions& options, SystemConstants& c);
// Its three parts, for a caller that knows what changed since `c` was filled: what the registers, the area and the
// settings give; what the textures give (and SystemOptions::resolution_scaled); what the draw's indices give, for which
// `regs` needs its draw_initiator, index_offset and reset_index alone. The last two say whether a word of `c` changed.
void fill_system_state(const SystemRegisters& regs, const SystemDraw& draw, const SystemOptions& options,
                       SystemConstants& c);
bool fill_system_textures(const TextureConstants& textures, const SystemOptions& options, SystemConstants& c);
bool fill_system_indices(const SystemRegisters& regs, const HostDraw& primitives, SystemConstants& c);

// NativeXRenderer's GuestColorRange (D139): the low and high color and alpha the guest format keeps (low color, low
// alpha, high color, high alpha). False for a format without one.
bool guest_color_range(uint32_t color_format, float range[4]);

// The float constants of one stage, packed as the translator reads them: entry n is the n th constant the shader's
// float bitmap names (all 256 with dynamic addressing, whose bitmap is all ones). `constants`: the stage's 256 vectors
// (`State::sent.constants`, the pixel stage's from word 1024). `out` holds 256 vectors. Returns the vectors written:
// the size of the shader's buffer.
// `large` gets a byte for each of them: bit c says that component c is not below kSmallConstant in size
// (../../shaders/matched.h).
uint32_t pack_float_constants(const bf_shaders::ShaderAnalysis& analysis, const uint32_t* constants, uint32_t* out,
                              uint8_t* large = nullptr);
// The same of vectors that are packed already.
void large_constants(const uint32_t* packed, uint32_t vectors, uint8_t* large);
// Whether all are small that a shader reads (DrawFactsAsked). `large` has room up to a multiple of 8.
bool small_constants(const uint8_t* large, const std::vector<uint8_t>& reads, uint32_t vectors);

constexpr uint32_t kBoolLoopWords = 40;  // 8 bool words, 32 loop words
constexpr uint32_t kFetchWords = 192;    // 32 slots of 6 words
// The bool and loop words, and the fetch words, as the buffers take them: the values last sent, as the register file
// holds them.
void bool_loop_constants(const bf::device::State& state, uint32_t out[kBoolLoopWords]);
void fetch_constants(const bf::device::State& state, uint32_t out[kFetchWords]);

}  // namespace bf::render::draw
