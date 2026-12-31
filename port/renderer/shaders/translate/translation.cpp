// The module, the program's loop and its control flow: see translation.h.

#include "translation.h"

#include <algorithm>
#include <bit>
#include <cstdio>

#include "../matched.h"
#include "../modification.h"

namespace bf_shaders::translate {

namespace {

// Descriptor sets, and the bindings of the constants' set.
constexpr uint32_t kSetSharedMemory = 0, kSetConstants = 1;
constexpr uint32_t kBindingSystem = 0, kBindingFloatVertex = 1, kBindingFloatPixel = 2, kBindingBoolLoop = 3,
                   kBindingFetch = 4;

// The members of the system constants, as our draw fills them (draw/src/constants.h). Those for an EDRAM in the shader
// keep their places. Eight of the SDK's lie elsewhere (translator_config.h, format 4); the members' numbers are the same.
enum class Kind { kUint, kInt, kFloat, kUint2, kFloat2, kFloat3, kUint4, kFloat4, kUint4x2, kUint4x4, kFloat4x4, kFloat4x6 };
struct SystemMember {
  const char* name;
  uint32_t offset;
  Kind kind;
  uint32_t sdk_offset = offset;
};
constexpr SystemMember kSystemConstants[] = {
    {"flags", 0, Kind::kUint},
    {"vertex_index_load_address", 4, Kind::kUint},
    {"vertex_index_endian", 8, Kind::kUint},
    {"line_loop_closing_index", 12, Kind::kUint},
    {"vertex_base_index", 16, Kind::kInt},
    {"vertex_index_reset", 20, Kind::kUint},
    {"compute_memexport_vertex_count", 24, Kind::kUint},
    {"user_clip_planes", 32, Kind::kFloat4x6, 28},
    {"vertex_index_min", 496, Kind::kUint},
    {"vertex_index_max", 500, Kind::kUint},
    {"ndc_scale", 128, Kind::kFloat3, 124},
    {"point_vertex_diameter_min", 140, Kind::kFloat, 136},
    {"ndc_offset", 144, Kind::kFloat3, 140},
    {"point_vertex_diameter_max", 156, Kind::kFloat, 152},
    {"point_constant_diameter", 160, Kind::kFloat2, 156},
    {"point_screen_diameter_to_ndc_radius", 168, Kind::kFloat2, 164},
    {"textures_resolution_scaled", 28, Kind::kUint, 172},
    {"texture_swizzled_signs", 176, Kind::kUint4x2},
    {"texture_swizzles", 208, Kind::kUint4x4},
    {"alpha_test_reference", 272, Kind::kFloat},
    {"alpha_to_mask", 276, Kind::kUint},
    {"edram_32bpp_tile_pitch_dwords_scaled", 280, Kind::kUint},
    {"edram_depth_base_dwords_scaled", 284, Kind::kUint},
    {"color_exp_bias", 288, Kind::kFloat4},
    {"edram_poly_offset_front_scale", 304, Kind::kFloat},
    {"edram_poly_offset_back_scale", 308, Kind::kFloat},
    {"edram_poly_offset_front_offset", 312, Kind::kFloat},
    {"edram_poly_offset_back_offset", 316, Kind::kFloat},
    {"edram_stencil_front", 320, Kind::kUint2},
    {"edram_stencil_back", 328, Kind::kUint2},
    {"edram_rt_base_dwords_scaled", 336, Kind::kUint4},
    {"edram_rt_format_flags", 352, Kind::kUint4},
    {"edram_rt_blend_factors_ops", 368, Kind::kUint4},
    {"edram_rt_keep_mask", 384, Kind::kUint4x2},
    {"edram_rt_clamp", 416, Kind::kFloat4x4},
    {"edram_blend_constant", 480, Kind::kFloat4},
    {"soft_shadow", 512, Kind::kFloat4x4},
    {"param_gen_reduced_scale_inv", 576, Kind::kFloat4},
    {"texture_scale", 504, Kind::kFloat2},  // ours, with scale_sent alone, so it stays the last
};

constexpr uint32_t Bytes(Kind kind) {
  switch (kind) {
    case Kind::kUint: case Kind::kInt: case Kind::kFloat: return 4;
    case Kind::kUint2: case Kind::kFloat2: return 8;
    case Kind::kFloat3: return 12;
    case Kind::kUint4: case Kind::kFloat4: return 16;
    case Kind::kUint4x2: return 32;
    case Kind::kUint4x4: case Kind::kFloat4x4: return 64;
    case Kind::kFloat4x6: return 96;
  }
  return 0;
}

// What every Vulkan 1.1 device reads in a uniform block, with no scalarBlockLayout asked for: an array begins on 16
// bytes, and a vector does not cross a line of 16. And no two members share a byte.
constexpr bool EveryDeviceReads() {
  for (const SystemMember& a : kSystemConstants) {
    const uint32_t bytes = Bytes(a.kind);
    if (bytes > 16 ? a.offset % 16 != 0 : a.offset % 4 != 0 || a.offset / 16 != (a.offset + bytes - 1) / 16) return false;
    for (const SystemMember& b : kSystemConstants) {
      if (&a != &b && a.offset < b.offset + Bytes(b.kind) && b.offset < a.offset + bytes) return false;
    }
  }
  return true;
}
static_assert(EveryDeviceReads());

constexpr uint32_t Field(uint64_t value, uint32_t at, uint32_t count) {
  return uint32_t(value >> at) & ((1u << count) - 1);
}

}  // namespace

Translation::Translation(const TranslatorConfig& config, const Program& program, uint64_t modification,
                         bool quad_predication)
    : config_(config), program_(program), modification_(modification), vertex_(program.vertex),
      spirv_13_(config.features.spirv_version >= kSpirv13), spirv_14_(config.features.spirv_version >= kSpirv14),
      buffer_storage_(spirv_13_ ? kStorageBuffer : kUniform),
      b_(config.features.spirv_version, 26u << 16 | 1) {
  const uint32_t range = config.features.max_storage_buffer_range;
  shared_memory_bindings_log2_ = range >= 512u << 20 ? 0 : range >= 256u << 20 ? 1 : 2;
  scale_[0] = std::max(config.scale_x, 1.0f);
  scale_[1] = std::max(config.scale_y, 1.0f);

  // The fields of ../modification.h.
  const uint64_t m = modification;
  interpolators_ = Field(m, 0, 16);
  uint32_t dynamic_registers;
  if (vertex_) {
    point_parameters_ = Field(m, 16, 1) != 0;
    dynamic_registers = Field(m, 17, 8);
    host_type_ = Field(m, 32, 4);
    nan_clip_ = (m & kVertexNanClip) != 0;
    rectangle_ = host_type_ == kHostRectangleListAsTriangleStrip;
  } else {
    centroids_ = Field(m, 16, 16);
    dynamic_registers = Field(m, 32, 8);
    param_gen_ = (m & kPixelParamGenEnable) != 0;
    param_gen_interpolator_ = Field(m, 41, 4);
    param_gen_point_ = Field(m, 45, 1) != 0;
    param_gen_texel_centre_ = (m & kPixelParamGenTexelCentre) != 0;
    param_gen_reduced_ = (m & kPixelParamGenReduced) != 0 || config.scale_sent;
    early_hint_ = Field(m, 46, 3) == 1;
    quad_ = quad_predication && config.quad_predication;
    if (config.exact_tiles) tile_index_fetches_ = FindTileIndexFetches(program);
  }
  if (config.zero_products == ZeroProducts::kNative || config.zero_products == ZeroProducts::kMinusZero) {
    zero_signs_.emplace(program);
  } else if (config.zero_products == ZeroProducts::kMarked && !vertex_) {
    marks_.emplace(program);
  }
  register_count_ = program.analysis.register_static_address_bound;
  if (program.analysis.uses_register_dynamic_addressing) register_count_ = std::max(register_count_, dynamic_registers);
}

bool Translation::supported(std::string* error) const {
  const char* problem = nullptr;
  if (program_.analysis.memexport_eM_written) {
    problem = "the shader exports to memory";
  } else if (vertex_) {
    if (host_type_ != kHostVertex && host_type_ != kHostPointListAsTriangleStrip && !rectangle_) {
      problem = "a kind of vertex shader other than plain, point list and rectangle list";
    } else if (Field(modification_, 25, 5) || Field(modification_, 36, 2)) {
      problem = "user clip planes, vertex kill by a cull distance or tessellation";
    } else if (nan_clip_ && !config_.features.clip_distance) {
      problem = "clipping of bad positions on a device without clip distances";
    }
  } else if (Field(modification_, 46, 3) > 1) {
    problem = "a depth of 24 bits made in the shader";
  }
  if (problem && error) *error = std::string("the translator does not make this form: ") + problem;
  return !problem;
}

std::vector<uint32_t> Translation::run() {
  declare_module();
  if (vertex_) declare_vertex(); else declare_pixel();
  begin_main();
  if (vertex_) begin_vertex(); else begin_pixel();
  const std::vector<FlowInstruction> instructions = UnpackFlow(program_.words.data(), program_.flow_pairs);
  if (quad_) find_quad_flow(instructions);
  begin_program();
  for (uint32_t i = 0; i < instructions.size(); ++i) {
    if (i && program_.has_label(i)) label(i);
    flow(i, instructions[i]);
  }
  end_program();
  if (!vertex_) end_pixel();
  return finish_module();
}

// The module.

void Translation::declare_module() {
  b_.capability(kCapabilityShader);
  if (!spirv_14_ && config_.features.signed_zero_inf_nan_preserve_float32) b_.extension("SPV_KHR_float_controls");
  if (config_.zero_products == ZeroProducts::kNative) b_.float_rules_each();
  b_.import("GLSL.std.450");

  void_ = b_.type_void();
  auto types = [&](Id (&ids)[5], Id scalar) {
    ids[1] = scalar;
    for (uint32_t i = 2; i <= 4; ++i) ids[i] = b_.type_vector(scalar, i);
  };
  types(bool_, b_.type_bool());
  types(int_, b_.type_int(true));
  types(uint_, b_.type_int(false));
  types(float_, b_.type_float());

  int_0_ = b_.constant_int(0);
  int4_0_ = b_.constant_composite(int_[4], {int_0_, int_0_, int_0_, int_0_});
  uint_0_ = b_.constant_uint(0);
  uint4_0_ = b_.constant_composite(uint_[4], {uint_0_, uint_0_, uint_0_, uint_0_});
  auto floats = [&](Id (&ids)[5], float value) {
    ids[1] = b_.constant_float(value);
    const Id members[4] = {ids[1], ids[1], ids[1], ids[1]};
    for (uint32_t i = 2; i <= 4; ++i) ids[i] = b_.constant_composite(float_[i], std::span(members, i));
  };
  floats(zero_, 0.0f);
  floats(one_, 1.0f);
  zero_one_ = b_.constant_composite(float_[2], {zero_[1], one_[1]});

  auto array = [&](Id element, uint32_t length) {
    const Id id = b_.type_array(element, b_.constant_uint(length), true);
    b_.decorate(id, kArrayStride, {16});
    return id;
  };
  const bool sdk = config_.format <= kSdkConfigFormat;
  auto uniform = [&](uint32_t binding, std::span<const Id> types, std::span<const SystemMember> members,
                     const char* type_name, const char* name) {
    const Id type = b_.type_struct(types, type_name);
    for (uint32_t i = 0; i < members.size(); ++i) {
      b_.member_name(type, i, members[i].name);
      b_.decorate_member(type, i, kOffset, {sdk ? members[i].sdk_offset : members[i].offset});
    }
    b_.decorate(type, kBlock);
    const Id id = b_.variable(kUniform, type, name);
    b_.decorate(id, kDescriptorSet, {kSetConstants});
    b_.decorate(id, kBinding, {binding});
    if (spirv_14_) interface_.push_back(id);
    return id;
  };

  const Id float4x4 = array(float_[4], 4), float4x6 = array(float_[4], 6);
  const Id uint4x2 = array(uint_[4], 2), uint4x4 = array(uint_[4], 4);
  std::vector<Id> system_types;
  const std::span<const SystemMember> members(kSystemConstants, std::size(kSystemConstants) - !config_.scale_sent);
  for (const SystemMember& member : members) {
    Id type = 0;
    switch (member.kind) {
      case Kind::kUint: type = uint_[1]; break;
      case Kind::kInt: type = int_[1]; break;
      case Kind::kFloat: type = float_[1]; break;
      case Kind::kUint2: type = uint_[2]; break;
      case Kind::kFloat2: type = float_[2]; break;
      case Kind::kFloat3: type = float_[3]; break;
      case Kind::kUint4: type = uint_[4]; break;
      case Kind::kFloat4: type = float_[4]; break;
      case Kind::kUint4x2: type = uint4x2; break;
      case Kind::kUint4x4: type = uint4x4; break;
      case Kind::kFloat4x4: type = float4x4; break;
      case Kind::kFloat4x6: type = float4x6; break;
    }
    system_types.push_back(type);
  }
  system_constants_ =
      uniform(kBindingSystem, system_types, members, "XeSystemConstants", "xe_uniform_system_constants");

  // The float constants the shader reads, packed (ShaderAnalysis::GetPackedFloatConstantIndex).
  if (program_.analysis.float_count) {
    const Id types_[] = {array(float_[4], program_.analysis.float_count)};
    if (marks_) {
      std::vector<uint8_t> reads(program_.analysis.float_count);
      for (uint32_t c = 0; c < 256; ++c) {
        const uint32_t packed = program_.analysis.GetPackedFloatConstantIndex(c);
        if (packed < reads.size()) reads[packed] = marks_->finite.reads()[c];
      }
      b_.name(types_[0], ConstantsMark(reads).c_str());
    }
    const SystemMember members[] = {{"float_constants", 0, Kind::kFloat4}};
    float_constants_ = uniform(vertex_ ? kBindingFloatVertex : kBindingFloatPixel, types_, members, "XeFloatConstants",
                               "xe_uniform_float_constants");
  }
  {
    const Id bools = array(uint_[4], 2), loops = array(uint_[4], 8);
    const Id types_[] = {bools, loops};
    const SystemMember members[] = {{"bool_constants", 0, Kind::kUint4}, {"loop_constants", 32, Kind::kUint4}};
    bool_loop_constants_ =
        uniform(kBindingBoolLoop, types_, members, "XeBoolLoopConstants", "xe_uniform_bool_loop_constants");
  }
  {
    const Id types_[] = {array(uint_[4], 32 * 6 / 4)};
    const SystemMember members[] = {{"fetch_constants", 0, Kind::kUint4}};
    fetch_constants_ = uniform(kBindingFetch, types_, members, "XeFetchConstants", "xe_uniform_fetch_constants");
  }

  // The guest's memory, in one binding or in 2 or 4 equal parts.
  const Id memory_types[] = {b_.type_runtime_array(uint_[1])};
  b_.decorate(memory_types[0], kArrayStride, {4});
  Id memory = b_.type_struct(memory_types, "XeSharedMemory");
  b_.member_name(memory, 0, "shared_memory");
  b_.decorate_member(memory, 0, kRestrict);
  b_.decorate_member(memory, 0, kNonWritable);
  b_.decorate_member(memory, 0, kOffset, {0});
  b_.decorate(memory, spirv_13_ ? kBlock : kBufferBlock);
  if (shared_memory_bindings_log2_) {
    memory = b_.type_array(memory, b_.constant_uint(1u << shared_memory_bindings_log2_), false);
  }
  shared_memory_ = b_.variable(buffer_storage_, memory, "xe_shared_memory");
  b_.decorate(shared_memory_, kDescriptorSet, {kSetSharedMemory});
  b_.decorate(shared_memory_, kBinding, {0});
  if (spirv_14_) interface_.push_back(shared_memory_);
}

void Translation::begin_main() {
  b_.begin_function("main");
  flags_ = system(kSystemFlags);
  auto local = [&](Id type, const char* name, Id initializer) {
    return b_.variable(kFunction, type, name, initializer);
  };
  predicate_ = local(bool_[1], "xe_var_predicate", b_.constant_bool(false));
  loop_count_ = local(uint_[4], "xe_var_loop_count", uint4_0_);
  address_register_ = local(int_[1], "xe_var_address_register", int_0_);
  loop_address_ = local(int_[4], "xe_var_loop_address", int4_0_);
  previous_scalar_ = local(float_[1], "xe_var_previous_scalar", zero_[1]);
  vertex_fetch_address_ = local(int_[1], "xe_var_vfetch_address", int_0_);
  fetch_lod_ = local(float_[1], "xe_var_tfetch_lod", zero_[1]);
  fetch_gradients_h_ = local(float_[3], "xe_var_tfetch_gradients_h", zero_[3]);
  fetch_gradients_v_ = local(float_[3], "xe_var_tfetch_gradients_v", zero_[3]);
  if (config_.soft_shadow_fetch_constant != UINT32_MAX && !vertex_) {
    soft_shadow_coordinates_ = local(float_[3], "xe_var_soft_shadow_coordinates", zero_[3]);
  }
  if (register_count_) {
    const Id type = b_.type_array(float_[4], b_.constant_uint(register_count_), true);
    registers_ = local(type, "xe_var_registers", 0);
  }
  if (rectangle_) {
    rectangle_vertex_ = local(uint_[1], "xe_var_rectangle_guest_vertex_index", uint_0_);
    const Id positions = b_.type_array(float_[4], b_.constant_uint(3), false);
    rectangle_position_ = local(positions, "xe_var_rectangle_per_vertex", 0);
    const Id distances = b_.type_array(float_[1], b_.constant_uint(3), false);
    if (nan_clip_) rectangle_clip_distance_ = local(distances, "xe_var_rectangle_clip_distance_0", 0);
    for (uint32_t i = 0; i < kMaxInterpolators; ++i) {
      if (!(interpolators_ >> i & 1)) continue;
      char name[48];
      std::snprintf(name, sizeof(name), "xe_var_rectangle_interpolator_%u", i);
      rectangle_interpolator_[i] = local(positions, name, 0);
    }
  }
}

std::vector<uint32_t> Translation::finish_module() {
  b_.return_if_open();
  if (!vertex_) {
    b_.execution_mode(kOriginUpperLeft);
    if (depth_) b_.execution_mode(kDepthReplacing);
    if (early_fragment_tests()) b_.execution_mode(kEarlyFragmentTests);
  }
  if (config_.zero_products == ZeroProducts::kNative) {
    // An operation without a word of its own is taken as it is written. The other form would let a driver fuse it with
    // another. Mesa's does not (the same code for every rule that stands here), and with that right given NVIDIA's draws
    // up to a thousandth of the points a little differently.
    b_.execution_mode_id(kFastMathDefault, {float_[1], b_.constant_uint(kFastNothing)});
  } else if (config_.features.signed_zero_inf_nan_preserve_float32) {
    b_.capability(kCapabilitySignedZeroInfNanPreserve);
    b_.execution_mode(kSignedZeroInfNanPreserve, {32});
  }
  b_.entry_point(vertex_ ? kExecutionModelVertex : kExecutionModelFragment, "main", interface_);
  // The samplers come after the textures in their set.
  for (uint32_t i = 0; i < samplers_.size(); ++i) {
    b_.decorate(samplers_[i].variable, kBinding, {uint32_t(textures_.size()) + i});
  }
  return b_.finish();
}

// The program's loop. A jump, a loop's end and its skip go on in the loop's next turn, where the switch leads to the
// label. Without labels there is no switch, and only a rectangle list needs a second turn.

void Translation::begin_program() {
  Block& before = b_.block();
  loop_header_ = &b_.new_block();
  Block& body = b_.new_block();
  loop_continue_ = &b_.new_block();
  loop_merge_ = &b_.new_block();
  loop_exit_ = rectangle_ ? &b_.new_block() : loop_merge_;
  b_.branch(*loop_header_);
  const bool has_switch = !program_.labels.empty();

  b_.go_to(*loop_header_);
  Id place = 0;
  if (has_switch) {
    next_place_ = b_.reserve();
    place = b_.op(OpPhi, int_[1], {int_0_, before.label, next_place_, loop_continue_->label});
  }
  b_.loop_merge(*loop_exit_, *loop_continue_, kLoopDontUnroll);
  b_.branch(body);
  b_.go_to(body);
  if (!has_switch) return;
  switch_header_ = &body;
  switch_merge_ = &b_.new_block();
  b_.selection_merge(*switch_merge_, kSelectionDontFlatten);
  switch_operands_ = {place, switch_merge_->label};
  body.successors.push_back(switch_merge_);
  Block& first = b_.new_block();
  switch_operands_.insert(switch_operands_.end(), {0, first.label});
  body.successors.push_back(&first);
  b_.go_to(first);
}

void Translation::end_program() {
  const bool has_switch = switch_header_ != nullptr;
  close_exec_condition();
  if (!b_.block().terminated) b_.branch(has_switch ? *switch_merge_ : *loop_merge_);
  if (has_switch) {
    b_.go_to(*switch_header_);
    b_.put(OpSwitch, switch_operands_);
    b_.go_to(*switch_merge_);
    b_.branch(*loop_merge_);
  }
  if (rectangle_) {
    b_.go_to(*loop_merge_);
    end_vertex();
    next_rectangle_vertex();
    if (!b_.block().terminated) b_.branch(*loop_exit_);
  }
  b_.go_to(*loop_continue_);
  if (has_switch) {
    if (next_place_operands_.empty()) next_place_operands_.push_back(b_.constant_int(-1));
    b_.op_as(next_place_, next_place_operands_.size() >= 2 ? OpPhi : OpCopyObject, int_[1], next_place_operands_);
  }
  b_.branch(*loop_header_);
  b_.go_to(*loop_exit_);
  if (vertex_ && !rectangle_) end_vertex();
}

void Translation::go_on_at(uint32_t flow_index) {
  next_place_operands_.push_back(b_.constant_int(int32_t(flow_index)));
  next_place_operands_.push_back(b_.block().label);
  b_.branch(*loop_continue_);
}

// Control flow.

void Translation::label(uint32_t flow_index) {
  close_exec_condition();
  Block& block = b_.new_block();
  switch_operands_.insert(switch_operands_.end(), {flow_index, block.label});
  switch_header_->successors.push_back(&block);
  if (!b_.block().terminated) b_.branch(block);
  b_.go_to(block);
}

void Translation::flow(uint32_t flow_index, const FlowInstruction& f) {
  if (f.is_exec()) return exec(flow_index, f);
  switch (f.op()) {
    case Flow::kLoopStart: loop_start(f); break;
    case Flow::kLoopEnd: loop_end(f); break;
    case Flow::kCondJmp: jump(flow_index, f); break;
    default: break;  // nothing to do for an alloc without memory export; the game has no calls
  }
}

void Translation::exec(uint32_t flow_index, const FlowInstruction& f) {
  exec_index_ = flow_index;
  set_exec_condition(f.when(), f.bool_constant(), f.condition());
  uint32_t sequence = f.exec_sequence();
  for (uint32_t i = 0; i < f.exec_count(); ++i, sequence >>= 2) {
    const uint32_t* words = program_.words.data() + size_t(f.exec_address() + i) * 3;
    if (!(sequence & 1)) {
      place_ = f.exec_address() + i;
      zeros_told_ = zero_signs_ ? zero_signs_->told(place_) : 0xFF;
      alu(ParseAlu(words, vertex_));
    } else if (FetchOf(words) == Fetch::kVertexFetch) {
      vertex_fetch(ParseVertexFetch(words, previous_full_fetch_));
    } else {
      const uint32_t place = f.exec_address() + i;
      texture_fetch(ParseTextureFetch(words), std::ranges::binary_search(tile_index_fetches_, place));
    }
  }
  if (f.exec_ends_program()) {
    close_instruction_predicate();
    if (!b_.block().terminated) b_.branch(switch_merge_ ? *switch_merge_ : *loop_merge_);
  }
  set_exec_condition(f.when(), f.bool_constant(), f.condition());
}

Id Translation::load_loop_constant(uint32_t index) {
  return load_member(bool_loop_constants_,
                     {b_.constant_int(1), b_.constant_int(int32_t(index >> 2)), b_.constant_int(int32_t(index & 3))});
}

// The loop's count and address go on a stack of four: the innermost loop's is the first component.
void Translation::loop_start(const FlowInstruction& f) {
  close_exec_condition();
  reopen();
  const Id constant = load_loop_constant(f.loop_constant());
  const Id int_8 = b_.constant_int(8);
  const Id counts = b_.load(loop_count_);
  const Id count = b_.op(OpBitFieldUExtract, uint_[1], {constant, int_0_, int_8});
  Id stack[4] = {count};
  for (uint32_t i = 0; i < 3; ++i) stack[1 + i] = b_.extract(counts, uint_[1], i);
  b_.store(b_.op(OpCompositeConstruct, uint_[4], stack), loop_count_);

  const Id addresses = b_.load(loop_address_);
  if (!f.loop_repeats()) {
    stack[0] = b_.op(OpBitcast, int_[1], {b_.op(OpBitFieldUExtract, uint_[1], {constant, int_8, int_8})});
  }
  for (uint32_t i = 0; i < 3; ++i) stack[1 + i] = b_.extract(addresses, int_[1], i);
  if (f.loop_repeats()) stack[0] = stack[1];
  b_.store(b_.op(OpCompositeConstruct, int_[4], stack), loop_address_);

  // A loop of no turns is skipped.
  const Id none = b_.op(OpIEqual, bool_[1], {count, uint_0_});
  Block& skip = b_.new_block();
  Block& body = b_.new_block();
  b_.selection_merge(body, kSelectionNone);
  b_.branch_if(none, skip, body, {1, 2});
  b_.go_to(skip);
  go_on_at(f.target());
  b_.go_to(body);
}

void Translation::loop_end(const FlowInstruction& f) {
  close_exec_condition();
  reopen();
  const Id counts = b_.load(loop_count_);
  const Id uint_1 = b_.constant_uint(1);
  const Id count = b_.op(OpISub, uint_[1], {b_.extract(counts, uint_[1], 0), uint_1});
  const Id addresses = b_.load(loop_address_);

  // The loop ends when the count is used up, or earlier when the predicate has the value the instruction names.
  const bool predicated = f.loop_breaks_on_predicate();
  const bool true_ends = predicated && f.condition();
  Id condition = b_.op(true_ends ? OpIEqual : OpINotEqual, bool_[1], {count, uint_0_});
  if (predicated) {
    const Id predicate = b_.load(predicate_);
    condition = b_.op(true_ends ? OpLogicalOr : OpLogicalAnd, bool_[1], {condition, predicate});
  }
  Block& again = b_.new_block();
  Block& after = b_.new_block();
  b_.selection_merge(after, kSelectionNone);
  if (true_ends) {
    b_.branch_if(condition, after, again, {1, 2});
  } else {
    b_.branch_if(condition, again, after, {2, 1});
  }

  b_.go_to(again);
  b_.store(b_.insert(count, counts, uint_[4], 0), loop_count_);
  const Id constant = load_loop_constant(f.loop_constant());
  const Id address = b_.extract(addresses, int_[1], 0);
  const Id int_8 = b_.constant_int(8), int_16 = b_.constant_int(16);
  const Id constant_int = b_.op(OpBitcast, int_[1], {constant});
  const Id step = b_.op(OpBitFieldSExtract, int_[1], {constant_int, int_16, int_8});
  b_.store(b_.insert(b_.op(OpIAdd, int_[1], {address, step}), addresses, int_[4], 0), loop_address_);
  go_on_at(f.target());

  b_.go_to(after);
  Id stack[4] = {};
  for (uint32_t i = 0; i < 3; ++i) stack[i] = b_.extract(counts, uint_[1], 1 + i);
  stack[3] = uint_0_;
  b_.store(b_.op(OpCompositeConstruct, uint_[4], stack), loop_count_);
  for (uint32_t i = 0; i < 3; ++i) stack[i] = b_.extract(addresses, int_[1], 1 + i);
  stack[3] = int_0_;
  b_.store(b_.op(OpCompositeConstruct, int_[4], stack), loop_address_);
}

void Translation::jump(uint32_t flow_index, const FlowInstruction& f) {
  const bool quad = quad_ && f.when() == When::kPredicate;
  if (quad) close_exec_condition();
  in_jump_ = quad;
  jump_index_ = flow_index;
  set_exec_condition(f.when(), f.bool_constant(), f.condition());
  in_jump_ = false;
  close_instruction_predicate();
  if (b_.block().terminated) return;
  go_on_at(f.target());
  if (quad) close_exec_condition();
}

void Translation::set_exec_condition(When when, uint32_t bool_constant, bool condition) {
  const uint32_t source = when == When::kPredicate ? kNone : bool_constant;
  if (when == When::kAlways) {
    if (!exec_merge_) return;
  } else if (exec_merge_ && exec_source_ == source && exec_condition_ == condition) {
    if (when == When::kBoolConstant) return;
    if (!exec_predicate_written_ && exec_quad_ == (quad_exec() && !in_jump_)) return;
  }
  close_exec_condition();
  if (when == When::kAlways) return;
  reopen();
  Id chosen;
  bool inside_when = condition;
  if (when == When::kBoolConstant) {
    const Id word = load_member(bool_loop_constants_, {int_0_, b_.constant_int(int32_t(bool_constant >> 7)),
                                                       b_.constant_int(int32_t(bool_constant >> 5 & 3))});
    chosen = test_bits(word, 1u << (bool_constant & 31));
  } else {
    chosen = b_.load(predicate_);
    exec_quad_ = false;
    if (quad_ && (in_jump_ || quad_exec())) {
      const Id lanes = condition ? chosen : not_(chosen);
      if (!in_jump_) {
        exec_quad_ = true;
        exec_lanes_ = lanes;
        chosen = any_in_quad(lanes);
        inside_when = true;
      } else if (quad_jumps_[jump_index_]) {
        // Jump only when all four do.
        chosen = not_(any_in_quad(not_(lanes)));
        inside_when = true;
      }
    }
  }
  exec_source_ = source;
  exec_condition_ = condition;
  exec_merge_ = &b_.new_block();
  b_.selection_merge(*exec_merge_, kSelectionDontFlatten);
  Block& inside = b_.new_block();
  b_.branch_if(chosen, inside_when ? inside : *exec_merge_, inside_when ? *exec_merge_ : inside);
  b_.go_to(inside);
}

void Translation::close_exec_condition() {
  close_instruction_predicate();
  if (exec_merge_) {
    if (!b_.block().terminated) b_.branch(*exec_merge_);
    b_.go_to(*exec_merge_);
    exec_merge_ = nullptr;
  }
  exec_predicate_written_ = false;
  exec_lanes_ = 0;
  exec_quad_ = false;
}

void Translation::set_instruction_predicate(bool predicated, bool condition) {
  if (!predicated) return close_instruction_predicate();
  if (instruction_merge_) {
    if (instruction_condition_ == condition) return;
    close_instruction_predicate();
  }
  // The exec already runs under the same condition.
  if (!exec_predicate_written_ && exec_merge_ && exec_source_ == kNone && exec_condition_ == condition) return;
  instruction_condition_ = condition;
  reopen();
  Id chosen = b_.load(predicate_);
  if (quad_ && quad_exec()) {
    instruction_lanes_ = condition ? chosen : not_(chosen);
    chosen = any_in_quad(instruction_lanes_);
    condition = true;
  }
  Block& inside = b_.new_block();
  instruction_merge_ = &b_.new_block();
  b_.selection_merge(*instruction_merge_, kSelectionNone);
  b_.branch_if(chosen, condition ? inside : *instruction_merge_, condition ? *instruction_merge_ : inside);
  b_.go_to(inside);
}

void Translation::close_instruction_predicate() {
  if (!instruction_merge_) return;
  if (!b_.block().terminated) b_.branch(*instruction_merge_);
  b_.go_to(*instruction_merge_);
  instruction_merge_ = nullptr;
  instruction_lanes_ = 0;
}

// The ground's quads.

// Which execs fetch with derivatives, and which jumps may be taken by four pixels together: all that a jump would skip
// must be masked by the predicate the jump tests, and must not change it.
void Translation::find_quad_flow(const std::vector<FlowInstruction>& flow) {
  const uint32_t count = uint32_t(flow.size());
  quad_execs_.assign(count, false);
  quad_jumps_.assign(count, false);
  auto instructions = [&](uint32_t index, auto each) {
    uint32_t sequence = flow[index].exec_sequence();
    for (uint32_t i = 0; i < flow[index].exec_count(); ++i, sequence >>= 2) {
      const uint32_t* words = program_.words.data() + size_t(flow[index].exec_address() + i) * 3;
      if (!each(words, (sequence & 1) != 0)) return false;
    }
    return true;
  };
  for (uint32_t i = 0; i < count; ++i) {
    if (!flow[i].is_exec()) continue;
    instructions(i, [&](const uint32_t* words, bool is_fetch) {
      if (is_fetch && FetchOf(words) == Fetch::kTextureFetch && ParseTextureFetch(words).use_computed_lod) {
        quad_execs_[i] = true;
      }
      return true;
    });
  }
  auto masked = [&](uint32_t index, bool needed) {
    const FlowInstruction& f = flow[index];
    if (f.op() == Flow::kNop || f.op() == Flow::kAlloc) return true;
    if (!f.is_exec() || f.exec_ends_program()) return false;
    const bool exec_masked = f.when() == When::kPredicate && f.condition() == needed;
    return instructions(index, [&](const uint32_t* words, bool is_fetch) {
      if (is_fetch) {
        if (FetchOf(words) == Fetch::kVertexFetch) return false;
        const TextureFetchInstruction fetch = ParseTextureFetch(words);
        return exec_masked || (fetch.predicated && fetch.condition == needed);
      }
      const AluInstruction alu = ParseAlu(words, vertex_);
      if (alu.vector_sets_predicate() || alu.scalar_sets_predicate()) return false;
      return exec_masked || (alu.predicated && alu.condition == needed);
    });
  };
  for (uint32_t i = 0; i < count; ++i) {
    const FlowInstruction& f = flow[i];
    if (f.op() != Flow::kCondJmp || f.when() != When::kPredicate || f.target() <= i || f.target() > count) continue;
    bool together = true;
    for (uint32_t k = i + 1; together && k < f.target(); ++k) {
      together = !program_.has_label(k) && masked(k, !f.condition());
    }
    quad_jumps_[i] = together;
  }
}

// Whether the condition holds in any of the four pixels, from the derivatives of 0 and 1.
Id Translation::any_in_quad(Id condition) {
  b_.capability(kCapabilityDerivativeControl);
  const Id value = b_.select(float_[1], condition, one_[1], zero_[1]);
  auto size = [&](Id v) { return b_.glsl(kFAbs, float_[1], {v}); };
  const Id across = size(b_.op(OpDPdxFine, float_[1], {value}));
  const Id row = b_.op(OpFAdd, float_[1], {value, across});
  const Id down = size(b_.op(OpDPdyFine, float_[1], {row}));
  const Id quad = b_.op(OpFAdd, float_[1], {row, down});
  const Id half = b_.constant_float(0.5f);
  return b_.op(OpFOrdGreaterThan, bool_[1], {quad, half});
}

// The pixels the open conditions hold for, 0 for all.
Id Translation::lane_mask() {
  if (exec_lanes_ && instruction_lanes_) return b_.op(OpLogicalAnd, bool_[1], {exec_lanes_, instruction_lanes_});
  return exec_lanes_ ? exec_lanes_ : instruction_lanes_;
}

void Translation::masked_store(Id value, Id pointer) {
  if (Id mask = lane_mask()) {
    if (const uint32_t count = b_.components(value); count > 1) mask = b_.smear(mask, bool_[count]);
    const Id old = b_.load(pointer);
    value = b_.select(b_.type_of(value), mask, value, old);
  }
  b_.store(value, pointer);
}

}  // namespace bf_shaders::translate
