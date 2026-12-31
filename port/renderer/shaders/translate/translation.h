// One shader on its way into one SPIR-V module, for translator.cpp only.
//
// The parts: translation.cpp the module, the program's loop and its control flow; vertex.cpp and pixel.cpp what comes
// before and after the game's own instructions; values.cpp operands, results and the guest's memory; alu.cpp and
// fetch.cpp the instructions.
//
// The game's program runs in a loop around a switch over its jump targets, as SPIR-V has no jumps. Its registers are
// variables. The order in which ids are made is the SDK's: where an expression makes several, they are written one
// after the other here, the last argument first, as the SDK's compiler (clang for Windows) evaluates them.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "../translator_config.h"
#include "analyze.h"
#include "finite.h"
#include "microcode.h"
#include "module_builder.h"
#include "tile_index.h"
#include "zero_sign.h"

namespace bf_shaders::translate {

// Members of the system constants (the block "xe_uniform_system_constants"), in the order of kSystemConstants.
enum SystemConstant : uint32_t {
  kSystemFlags = 0,
  kSystemIndexLoadAddress = 1,
  kSystemIndexEndian = 2,
  kSystemLineLoopClosingIndex = 3,
  kSystemVertexBaseIndex = 4,
  kSystemVertexIndexMin = 8,
  kSystemVertexIndexMax = 9,
  kSystemNdcScale = 10,
  kSystemPointVertexDiameterMin = 11,
  kSystemNdcOffset = 12,
  kSystemPointVertexDiameterMax = 13,
  kSystemPointConstantDiameter = 14,
  kSystemPointScreenDiameterToNdcRadius = 15,
  kSystemTexturesResolutionScaled = 16,
  kSystemTextureSwizzledSigns = 17,
  kSystemTextureSwizzles = 18,
  kSystemAlphaTestReference = 19,
  kSystemColorExpBias = 23,
  kSystemColorClamp = 34,
  kSystemSoftShadow = 36,
  kSystemParamGenReducedScaleInv = 37,
  kSystemTextureScale = 38,
};

// Bits of the member "flags".
enum SystemFlag : uint32_t {
  kFlagIndexLoad = 1u << 1, kFlagIndexLoad32Bit = 1u << 2, kFlagXYDividedByW = 1u << 8, kFlagZDividedByW = 1u << 9,
  kFlagWNotReciprocal = 1u << 10, kFlagPrimitivePolygonal = 1u << 11, kFlagPrimitiveLine = 1u << 12,
  kFlagAlphaPassIfLess = 1u << 16, kFlagAlphaPassIfEqual = 1u << 17, kFlagAlphaPassIfGreater = 1u << 18,
  kFlagColor0ToGamma = 1u << 19,
};

class Translation {
 public:
  Translation(const TranslatorConfig& config, const Program& program, uint64_t modification, bool quad_predication);

  // False with an `error` for a modification or a program this translator does not take.
  bool supported(std::string* error) const;
  std::vector<uint32_t> run();

 private:
  using Block = ModuleBuilder::Block;
  static constexpr uint32_t kNone = UINT32_MAX;

  // translation.cpp: the module.
  void declare_module();
  void begin_main();
  std::vector<uint32_t> finish_module();
  // The program's loop and its control flow.
  void begin_program();
  void end_program();
  void label(uint32_t flow_index);
  void flow(uint32_t flow_index, const FlowInstruction& f);
  void exec(uint32_t flow_index, const FlowInstruction& f);
  void loop_start(const FlowInstruction& f);
  void loop_end(const FlowInstruction& f);
  void jump(uint32_t flow_index, const FlowInstruction& f);
  // The program goes on at this control flow instruction in the loop's next turn.
  void go_on_at(uint32_t flow_index);
  Id load_loop_constant(uint32_t index);
  // The conditions an exec and one instruction run under. The same condition again stays in the open block.
  void set_exec_condition(When when, uint32_t bool_constant, bool condition);
  void close_exec_condition();
  void set_instruction_predicate(bool predicated, bool condition);
  void close_instruction_predicate();
  // After an end of the program: what follows goes in a block nothing leads to.
  void reopen() {
    if (b_.block().terminated) b_.go_to(b_.new_block());
  }

  // Four pixels run a divergent condition of the ground's shaders together, so that a fetch between them has the
  // derivatives of all four. What the pixels outside the condition would write is masked out (T-0245, D264).
  void find_quad_flow(const std::vector<FlowInstruction>& flow);
  bool quad_exec() const { return exec_index_ < quad_execs_.size() && quad_execs_[exec_index_]; }
  Id any_in_quad(Id condition);
  Id lane_mask();
  void masked_store(Id value, Id pointer);

  // vertex.cpp.
  void declare_vertex();
  void begin_vertex();
  void end_vertex();
  void store_vertex_index(Id index);
  Id load_strip_vertex_index(Id index);
  void next_rectangle_vertex();
  void write_rectangle_corner();

  // pixel.cpp.
  void declare_pixel();
  void begin_pixel();
  void end_pixel();
  Id param_gen_position(uint32_t axis, Id scale_inverse);  // the pixel's place in the game's own pixels
  void test_alpha();
  void write_colors();
  // The interpolator that takes the pixel's position, or kNone.
  uint32_t param_gen_register() const {
    return param_gen_ && param_gen_interpolator_ < register_count_ ? param_gen_interpolator_ : kNone;
  }
  bool early_fragment_tests() const { return early_hint_ && program_.analysis.implicit_early_z_write_allowed(); }

  // values.cpp.
  Id system(SystemConstant member) { return load_member(system_constants_, {b_.constant_int(int32_t(member))}); }
  Id system(SystemConstant member, uint32_t element) {
    return load_member(system_constants_, {b_.constant_int(int32_t(member)), b_.constant_int(int32_t(element))});
  }
  Id system(SystemConstant member, uint32_t element, uint32_t component) {
    return load_member(system_constants_, {b_.constant_int(int32_t(member)), b_.constant_int(int32_t(element)),
                                           b_.constant_int(int32_t(component))});
  }
  Id load_member(Id uniform, std::initializer_list<Id> indices) {
    return b_.load(b_.access_chain(kUniform, uniform, indices));
  }
  // Whether any of the bits is set.
  Id test_bits(Id value, uint32_t bits) {
    const Id mask = b_.constant_uint(bits);
    return b_.op(OpINotEqual, bool_[1], {b_.op(OpBitwiseAnd, uint_[1], {value, mask}), uint_0_});
  }
  Id flag(SystemFlag bit) { return test_bits(flags_, bit); }
  Id not_(Id condition) { return b_.op(OpLogicalNot, bool_[1], {condition}); }
  // A scalar in every component. Of a constant it is a constant.
  Id smear(Id scalar, Id type);
  Id smear(float value, Id type) { return smear(b_.constant_float(value), type); }

  Id storage_index(Address address, uint32_t index, bool float_constant);
  Id load_operand(const Operand& operand);  // all four components, without the modifiers
  Id modify(Id value, const Operand& operand, bool invert_negate = false, bool force_absolute = false);
  Id unmodified_components(Id storage, const Operand& operand, uint32_t components);
  Id components(Id storage, const Operand& operand, uint32_t components, bool invert_negate = false,
                bool force_absolute = false) {
    return modify(unmodified_components(storage, operand, components), operand, invert_negate, force_absolute);
  }
  // The first two components of a scalar operation. `second` is `first` when the operand names one twice.
  void scalar_pair(Id storage, const Operand& operand, Id& first, Id& second, bool invert_negate = false,
                   bool force_absolute = false);
  Id absolute(Id value, const Operand& operand);
  void store_result(const Result& result, Id value);

  Id endian_swap(Id value, Id endian);
  Id load_shared_memory(Id address);  // one word at a word's address
  Id gamma_to_linear(Id gamma, bool saturated);
  Id linear_to_gamma(Id linear, bool saturated);

  // alu.cpp.
  void alu(const AluInstruction& i);
  Id vector_operation(const AluInstruction& i, bool& predicate_written);
  Id scalar_operation(const AluInstruction& i, bool& predicate_written);
  Id cube(const AluInstruction& i, Id operand, uint32_t used);
  // `finite`: finite_factors of the product, for its mark.
  Id zero_if_a_factor_is_zero(Id product, Id a_absolute, Id b_absolute, uint32_t finite = 0);
  // Of a product of this instruction, the vector operation's of one component or the scalar one's: bit 0 when the first
  // factor is finite in a draw of small numbers, bit 1 for the second. 0 where something may tell the sign of its zero,
  // which a plain product has and the tested one has not, and in a module without marks.
  uint32_t finite_factors(uint32_t component) const;
  uint32_t finite_scalar_factors() const;
  // Whether this instruction's products take the form a card's own multiply is known by, for the vector or the scalar one.
  bool native_products(bool of_scalar) const {
    return !(zeros_told_ & (of_scalar ? ZeroSigns::kScalar : ZeroSigns::kScalar - 1));
  }
  Id native_product(Id a, Id b);
  void kill_pixel(Id condition);

  // fetch.cpp.
  struct TextureImages {  // each the unsigned and the signed one
    Id sampler, flat[2], volume[2];
  };
  Id fetch_constant_word(uint32_t word);
  void vertex_fetch(const VertexFetchInstruction& i);
  Id vertex_components(const VertexFetchInstruction& i, Id words, uint32_t word_count, const uint32_t (&place)[4],
                       uint32_t used);
  // `exact`: the texel that the coordinates are in, and not the one the card rounds them to (tile_index.h).
  void texture_fetch(const TextureFetchInstruction& i, bool exact);
  uint32_t texture_binding(uint32_t fetch_constant, Dimension dimension, bool is_signed);
  uint32_t sampler_binding(uint32_t fetch_constant, Filter mag, Filter min, Filter mip, uint32_t aniso);
  Id sampled_image(Id image, Id sampler);
  void fetch_texture(const TextureFetchInstruction& i, uint32_t wanted, bool computes_lod, uint32_t shadow_components,
                     bool exact, Id (&result)[4]);
  Id texture_layers(Id word_2);
  void texture_size(const TextureFetchInstruction& i, uint32_t needed, Id data_is_3d, Id (&size)[3]);
  Id volume_coordinate(const TextureFetchInstruction& i, Id z, float offset, Id size, Id data_is_3d);
  void cube_direction(float face_offset, Id (&coordinates)[3]);
  void sample_both(const Id (&image)[2], Id sampler, Id place, const Id (&lod)[2], const Id (&any)[2],
                   Id (&sampled)[2], bool own_slopes = false);
  void sample_texture(const TextureFetchInstruction& i, uint32_t wanted, bool computes_lod, const TextureImages& images,
                      const Id (&coordinates)[3], const Id (&size)[3], Id data_is_3d, Id signs, uint32_t signs_at,
                      Id (&result)[4]);
  void texture_gradients(const TextureFetchInstruction& i, const Id (&coordinates)[3], const Id (&size)[3], Id scale,
                         Id (&gradient)[2]);
  void sample_stack(const TextureFetchInstruction& i, bool computes_lod, const TextureImages& images,
                    const Id (&coordinates)[3], Id depth, Id word_4, const Id (&detail)[2], const Id (&any)[2],
                    Id (&sampled)[2]);
  Id soft_shadow(Id receiver, bool taps_first, Id original, uint32_t component_count);
  bool is_soft_shadow_tap(const Operand& operand) const;

  struct TextureBinding {
    uint32_t fetch_constant;
    Dimension dimension;
    bool is_signed;
    Id variable;
  };
  struct SamplerBinding {
    uint32_t fetch_constant;
    Filter mag, min, mip;
    uint32_t aniso;
    Id variable;
  };

  const TranslatorConfig& config_;
  const Program& program_;
  const uint64_t modification_;
  const bool vertex_, spirv_13_, spirv_14_;
  const StorageClass buffer_storage_;  // of the shared memory
  uint32_t shared_memory_bindings_log2_ = 0;
  uint32_t register_count_ = 0;
  float scale_[2] = {1.0f, 1.0f};  // of the screen's pixels, across and down

  // The modification's fields.
  uint32_t interpolators_ = 0;
  uint32_t host_type_ = 0;
  bool point_parameters_ = false, nan_clip_ = false;
  uint32_t centroids_ = 0, param_gen_interpolator_ = 0;
  bool param_gen_ = false, param_gen_point_ = false, param_gen_texel_centre_ = false, param_gen_reduced_ = false;
  bool early_hint_ = false;
  bool rectangle_ = false;  // a rectangle list: the program runs for all three guest vertices

  ModuleBuilder b_;

  // Types by their number of components, and constants.
  Id void_ = 0, bool_[5] = {}, int_[5] = {}, uint_[5] = {}, float_[5] = {};
  Id int_0_ = 0, int4_0_ = 0, uint_0_ = 0, uint4_0_ = 0;
  Id zero_[5] = {}, one_[5] = {};  // floats, by the number of components
  Id zero_one_ = 0;                // (0, 1)

  // What the module gets from outside and gives.
  std::vector<Id> interface_;
  Id system_constants_ = 0, float_constants_ = 0, bool_loop_constants_ = 0, fetch_constants_ = 0;
  Id shared_memory_ = 0;
  std::vector<TextureBinding> textures_;
  std::vector<SamplerBinding> samplers_;
  Id interpolator_[kMaxInterpolators] = {};  // out of a vertex shader, into a pixel shader
  Id vertex_index_ = 0, per_vertex_ = 0, point_coordinates_ = 0, point_size_ = 0;
  Id fragment_coordinates_ = 0, front_facing_ = 0;
  Id color_[kMaxColorTargets] = {}, depth_ = 0;

  // Where a zero's sign can be told, when the configuration asks for native products, and that of this instruction.
  std::optional<ZeroSigns> zero_signs_;
  std::vector<uint32_t> tile_index_fetches_;  // the places of the fetches that take exactly the texel they are in
  uint8_t zeros_told_ = 0xFF;
  // Of a module that names the tests for a factor of 0 that a draw may do without (matched.h, TestMark).
  struct Marks {
    explicit Marks(const Program& program) : signs(program), finite(program) {}
    ZeroSigns signs;
    FiniteNumbers finite;
  };
  std::optional<Marks> marks_;
  uint32_t place_ = 0;  // of this instruction in the program

  // Variables of the program.
  Id flags_ = 0;  // the system constants' flags, loaded once
  Id predicate_ = 0, loop_count_ = 0, address_register_ = 0, loop_address_ = 0, previous_scalar_ = 0;
  Id vertex_fetch_address_ = 0, fetch_lod_ = 0, fetch_gradients_h_ = 0, fetch_gradients_v_ = 0;
  Id registers_ = 0;
  Id point_size_edge_flag_kill_vertex_ = 0;
  Id kill_pixel_ = 0;
  Id rectangle_vertex_ = 0, rectangle_position_ = 0, rectangle_clip_distance_ = 0;
  Id rectangle_interpolator_[kMaxInterpolators] = {};

  // The soft shadow filter: the register the last fetch of the shadow map went to, and what it fetched with.
  uint32_t soft_shadow_register_ = kNone, soft_shadow_components_ = 0;
  uint32_t soft_shadow_sampler_ = kNone, soft_shadow_texture_ = kNone;
  Id soft_shadow_coordinates_ = 0;

  // The program's loop.
  Block *loop_header_ = nullptr, *loop_continue_ = nullptr, *loop_merge_ = nullptr, *loop_exit_ = nullptr;
  Block *switch_header_ = nullptr, *switch_merge_ = nullptr;
  std::vector<uint32_t> switch_operands_;
  Id next_place_ = 0;
  std::vector<uint32_t> next_place_operands_;

  // The open conditions. `source` is a bool constant's number, or kNone for the predicate.
  Block *exec_merge_ = nullptr, *instruction_merge_ = nullptr;
  uint32_t exec_source_ = 0;
  bool exec_condition_ = false, instruction_condition_ = false, exec_predicate_written_ = false;

  bool quad_ = false, exec_quad_ = false, in_jump_ = false;
  uint32_t exec_index_ = 0, jump_index_ = 0;
  std::vector<bool> quad_execs_, quad_jumps_;
  Id exec_lanes_ = 0, instruction_lanes_ = 0;

  uint32_t previous_full_fetch_[3] = {};
};

}  // namespace bf_shaders::translate
