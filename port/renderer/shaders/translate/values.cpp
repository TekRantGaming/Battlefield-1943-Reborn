// Operands and results of the game's instructions, and the guest's memory: see translation.h.

#include <algorithm>
#include <bit>

#include "translation.h"

namespace bf_shaders::translate {

Id Translation::smear(Id scalar, Id type) {
  if (!b_.is_constant(scalar)) return b_.smear(scalar, type);
  const uint32_t count = b_.type_components(type);
  if (count == 1) return scalar;
  const Id members[4] = {scalar, scalar, scalar, scalar};
  return b_.constant_composite(type, std::span(members, count));
}

// Registers and float constants.

Id Translation::storage_index(Address address, uint32_t index, bool float_constant) {
  reopen();
  const ShaderAnalysis& analysis = program_.analysis;
  if (address == Address::kAbsolute) {
    if (float_constant) index = analysis.GetPackedFloatConstantIndex(index);
    return b_.constant_int(index == UINT32_MAX ? 0 : int32_t(index));
  }
  const Id pointer = address == Address::kAddressRegister
                         ? address_register_
                         : b_.access_chain(kFunction, loop_address_, {int_0_});
  Id place = b_.load(pointer);
  if (index) place = b_.op(OpIAdd, int_[1], {place, b_.constant_int(int32_t(index))});
  // The console reads nothing outside the constants. A driver may read or write anything there (D405).
  const uint32_t bound = float_constant ? analysis.float_count : register_count_;
  if (bound && config_.relative_index_clamp) {
    place = b_.glsl(kSClamp, int_[1], {place, int_0_, b_.constant_int(int32_t(bound - 1))});
  }
  return place;
}

Id Translation::load_operand(const Operand& operand) {
  const bool constant = operand.source == Source::kFloatConstant;
  const Id index = storage_index(operand.address, operand.index, constant);
  return b_.load(constant ? b_.access_chain(kUniform, float_constants_, {int_0_, index})
                          : b_.access_chain(kFunction, registers_, {index}));
}

Id Translation::modify(Id value, const Operand& operand, bool invert_negate, bool force_absolute) {
  const Id type = b_.type_of(value);
  if (operand.absolute || force_absolute) value = b_.glsl(kFAbs, type, {value});
  if (operand.negated != invert_negate) value = b_.exact(OpFNegate, type, {value});
  return value;
}

Id Translation::unmodified_components(Id storage, const Operand& operand, uint32_t components) {
  if (components == 0b1111 && operand.in_order()) return storage;
  uint32_t picked[4], count = 0;
  for (uint32_t i = 0; i < 4; ++i) {
    if (components >> i & 1) picked[count++] = operand.component(i);
  }
  return b_.swizzle(float_[count], storage, std::span(picked, count));
}

void Translation::scalar_pair(Id storage, const Operand& operand, Id& first, Id& second, bool invert_negate,
                              bool force_absolute) {
  first = second = components(storage, operand, 0b0001, invert_negate, force_absolute);
  if (operand.component(0) != operand.component(1)) {
    second = components(storage, operand, 0b0010, invert_negate, force_absolute);
  }
}

Id Translation::absolute(Id value, const Operand& operand) {
  if (operand.absolute && !operand.negated) return value;
  return b_.glsl(kFAbs, b_.type_of(value), {value});
}

// `value` has the components of the operation's result that are used, in order, or is one scalar for all of them.
// Without a value the target's components can only be set to 0 and 1.
void Translation::store_result(const Result& result, Id value) {
  const uint32_t written = result.used_write_mask();
  if (!written) return;
  reopen();
  Id pointer = 0;
  bool clamped = result.clamped;
  switch (result.target) {
    case Target::kRegister:
      pointer = b_.access_chain(kFunction, registers_, {storage_index(result.address, result.index, false)});
      break;
    case Target::kInterpolator: pointer = interpolator_[result.index]; break;
    case Target::kPosition: pointer = b_.access_chain(kOutput, per_vertex_, {int_0_}); break;
    case Target::kPointSizeEdgeFlagKillVertex: pointer = point_size_edge_flag_kill_vertex_; break;
    case Target::kColor: pointer = color_[result.index]; break;
    case Target::kDepth:
      pointer = depth_;
      clamped = true;
      break;
    default: break;
  }
  if (!pointer) return;

  uint32_t ones = 0;
  uint32_t constants = result.used_constant_components(ones);
  if (!value) constants = written;
  const uint32_t values = written & ~constants;
  const uint32_t count = value ? b_.components(value) : 0;
  if (clamped && values) value = b_.glsl(kNClamp, float_[count], {value, zero_[count], one_[count]});

  // Where each written component is in `value`.
  uint32_t from[4] = {};
  if (count > 1) {
    uint32_t place[4] = {}, next = 0;
    const uint32_t used = result.used_result_components();
    for (uint32_t i = 0; i < 4; ++i) {
      if (used >> i & 1) place[i] = std::min(next++, count - 1);
    }
    for (uint32_t i = 0; i < 4; ++i) {
      if (values >> i & 1) from[i] = place[result.components[i]];
    }
  }

  const Id type = b_.pointee(b_.type_of(pointer));
  const uint32_t target_count = b_.type_components(type);
  auto constant = [&](uint32_t i) { return ones >> i & 1 ? one_[1] : zero_[1]; };
  // `first` and `second` shuffled: `pick` gives the component for each of the target's.
  auto shuffle = [&](Id first, Id second, auto pick) {
    uint32_t operands[6] = {first, second};
    for (uint32_t i = 0; i < target_count; ++i) operands[2 + i] = pick(i);
    return b_.op(OpVectorShuffle, type, std::span(operands, 2 + target_count));
  };
  Id stored;
  if (written != (1u << target_count) - 1) {
    // Some components stay.
    stored = b_.load(pointer);
    if (constants) {
      stored = shuffle(stored, zero_one_, [&](uint32_t i) {
        return constants >> i & 1 ? target_count + (ones >> i & 1) : i;
      });
    }
    if (values && count > 1) {
      stored = shuffle(stored, value, [&](uint32_t i) { return values >> i & 1 ? target_count + from[i] : i; });
    } else {
      for (uint32_t i = 0; i < target_count; ++i) {
        if (values >> i & 1) stored = b_.insert(value, stored, type, i);
      }
    }
  } else if (!constants) {
    bool in_order = count == target_count;
    for (uint32_t i = 0; i < target_count; ++i) in_order &= from[i] == i;
    if (count == 1) {
      stored = b_.smear(value, type);
    } else {
      stored = in_order ? value : b_.swizzle(type, value, std::span(from, target_count));
    }
  } else if (!values) {
    Id members[4];
    for (uint32_t i = 0; i < target_count; ++i) members[i] = constant(i);
    stored = target_count > 1 ? b_.constant_composite(type, std::span(members, target_count)) : members[0];
  } else if (count > 1) {
    stored = shuffle(value, zero_one_, [&](uint32_t i) {
      return constants >> i & 1 ? count + (ones >> i & 1) : from[i];
    });
  } else {
    Id members[4];
    for (uint32_t i = 0; i < target_count; ++i) members[i] = constants >> i & 1 ? constant(i) : value;
    stored = b_.op(OpCompositeConstruct, type, std::span(members, target_count));
  }

  if (result.target == Target::kPointSizeEdgeFlagKillVertex && written & 1) {
    // The point size is held between the draw's limits. As integers: a negative one, the draw's own size, stays.
    Id size = b_.op(OpBitcast, int_[1], {b_.extract(stored, float_[1], 0)});
    const Id lowest = b_.op(OpBitcast, int_[1], {system(kSystemPointVertexDiameterMin)});
    size = b_.glsl(kSMax, int_[1], {lowest, size});
    const Id highest = b_.op(OpBitcast, int_[1], {system(kSystemPointVertexDiameterMax)});
    size = b_.glsl(kSMin, int_[1], {highest, size});
    stored = b_.insert(b_.op(OpBitcast, float_[1], {size}), stored, float_[3], 0);
  }
  masked_store(stored, pointer);
}

// The guest's memory.

// Words of the guest's byte order, as the fetch constant's or the draw's `endian` says: 1 swaps the bytes of each half,
// 2 all four, 3 the halves.
Id Translation::endian_swap(Id value, Id endian) {
  const Id type = b_.type_of(value);
  const Id scalars[] = {b_.constant_uint(8), b_.constant_uint(0x00FF00FF), b_.constant_uint(16)};
  const Id uint_8 = smear(scalars[0], type), low_bytes = smear(scalars[1], type), uint_16 = smear(scalars[2], type);
  auto is = [&](uint32_t kind) { return b_.op(OpIEqual, bool_[1], {endian, b_.constant_uint(kind)}); };
  const Id is_8_in_16 = is(1), is_8_in_32 = is(2);
  {
    If swap(b_, b_.op(OpLogicalOr, bool_[1], {is_8_in_16, is_8_in_32}), kSelectionNone);
    const Id low = b_.op(OpBitwiseAnd, type, {value, low_bytes});
    const Id low_up = b_.op(OpShiftLeftLogical, type, {low, uint_8});
    const Id high = b_.op(OpShiftRightLogical, type, {value, uint_8});
    const Id high_down = b_.op(OpBitwiseAnd, type, {high, low_bytes});
    const Id swapped = b_.op(OpBitwiseOr, type, {high_down, low_up});
    swap.end();
    value = swap.phi(swapped, value);
  }
  const Id is_16_in_32 = is(3);
  If swap(b_, b_.op(OpLogicalOr, bool_[1], {is_8_in_32, is_16_in_32}), kSelectionNone);
  const Id int_16 = b_.constant_int(16);
  const Id upper = b_.op(OpShiftRightLogical, type, {value, uint_16});
  const Id swapped = b_.op(OpBitFieldInsert, type, {upper, value, int_16, int_16});
  swap.end();
  return swap.phi(swapped, value);
}

Id Translation::load_shared_memory(Id address) {
  constexpr uint32_t kAddressBits = 29 - 2;  // 512 MB of words
  if (!shared_memory_bindings_log2_) {
    if (config_.shared_memory_address_mask) {
      address = b_.op(OpBitwiseAnd, int_[1], {address, b_.constant_int((1 << kAddressBits) - 1)});
    }
    return b_.load(b_.access_chain(buffer_storage_, shared_memory_, {int_0_, address}));
  }
  // The device's buffers are smaller: the address's upper bits choose one of 2 or 4.
  const uint32_t bits = kAddressBits - shared_memory_bindings_log2_;
  const Id shift = b_.constant_uint(bits);
  const Id binding = b_.op(OpShiftRightLogical, uint_[1], {b_.op(OpBitcast, uint_[1], {address}), shift});
  address = b_.op(OpBitwiseAnd, int_[1], {address, b_.constant_int((1 << bits) - 1)});
  const Id value = b_.reserve();
  std::vector<uint32_t> operands = {uint_0_, b_.block().label};
  Switch choose(b_, binding, kSelectionDontFlatten);
  for (uint32_t i = 0; i < 1u << shared_memory_bindings_log2_; ++i) {
    choose.begin_case(i);
    const Id word =
        b_.load(b_.access_chain(buffer_storage_, shared_memory_, {b_.constant_int(int32_t(i)), int_0_, address}));
    operands.insert(operands.end(), {word, b_.block().label});
  }
  choose.end();
  return b_.op_as(value, OpPhi, uint_[1], operands);
}

// The console's gamma: four straight pieces, exact at the steps of its 10 bit linear values.

Id Translation::gamma_to_linear(Id gamma, bool saturated) {
  const Id type = b_.type_of(gamma);
  const uint32_t count = b_.type_components(type);
  const Id one = smear(1.0f, type);
  if (!saturated) gamma = b_.glsl(kNClamp, type, {gamma, zero_[count], one});
  const Op by_one = count > 1 ? OpVectorTimesScalar : OpFMul;
  if (config_.short_ways) {
    // The four pieces grow steeper, so the greatest of their lines is the one that counts. A product with 2, 4 or 8 is
    // exact, so one step for it and the sum gives what two would. It has to be marked exact all the same: NVIDIA's driver
    // else takes 510 times the gamma for twice its 255. The same as below for every number (docs/r2d/temporal.md).
    const Id bytes = b_.exact(by_one, type, {gamma, b_.constant_float(255.0f)});
    Id most = bytes;
    for (const auto& [slope, start] : {std::pair{2.0f, -64.0f}, {4.0f, -256.0f}, {8.0f, -1024.0f}}) {
      most = b_.glsl(kNMax, type, {most, b_.exact(kFma, type, {bytes, smear(slope, type), smear(start, type)})});
    }
    const Id high = b_.op(OpFOrdGreaterThanEqual, bool_[count], {most, smear(512.0f, type)});
    const Id of_high = smear(1.0f / 128.0f, type), of_low = smear(1.0f / 256.0f, type);
    const Id more = b_.glsl(kTrunc, type, {b_.exact(OpFMul, type, {most, b_.select(type, high, of_high, of_low)})});
    return b_.exact(by_one, type, {b_.exact(OpFAdd, type, {most, more}), b_.constant_float(1.0f / 1023.0f)});
  }
  auto from = [&](float start) {
    return b_.op(OpFOrdGreaterThanEqual, bool_[count], {gamma, smear(start, type)});
  };
  auto pick = [&](Id condition, float yes, float no) {
    const Id no_id = smear(no, type), yes_id = smear(yes, type);
    return b_.select(type, condition, yes_id, no_id);
  };
  const Id from_3 = from(192.0f / 255.0f);
  const Id scale_3_or_2 = pick(from_3, 8.0f / 1024.0f, 4.0f / 1024.0f);
  const Id offset_3_or_2 = pick(from_3, -1024.0f, -256.0f);
  const Id from_1 = from(64.0f / 255.0f);
  const Id scale_1_or_0 = pick(from_1, 2.0f / 1024.0f, 1.0f / 1024.0f);
  const Id offset_1_or_0 = pick(from_1, -64.0f, 0.0f);
  const Id from_2 = from(96.0f / 255.0f);
  const Id scale = b_.select(type, from_2, scale_3_or_2, scale_1_or_0);
  const Id offset = b_.select(type, from_2, offset_3_or_2, offset_1_or_0);

  Id linear = b_.exact(by_one, type, {gamma, b_.constant_float(255.0f * 1024.0f)});
  linear = b_.exact(OpFMul, type, {linear, scale});
  linear = b_.exact(OpFAdd, type, {linear, offset});
  const Id steps = b_.glsl(kTrunc, type, {b_.exact(OpFMul, type, {linear, scale})});
  linear = b_.exact(OpFAdd, type, {linear, steps});
  return b_.exact(by_one, type, {linear, b_.constant_float(1.0f / 1023.0f)});
}

Id Translation::linear_to_gamma(Id linear, bool saturated) {
  const Id type = b_.type_of(linear);
  const uint32_t count = b_.type_components(type);
  const Id one = smear(1.0f, type);
  if (!saturated) linear = b_.glsl(kNClamp, type, {linear, zero_[count], one});
  auto from = [&](float start) {
    return b_.op(OpFOrdGreaterThanEqual, bool_[count], {linear, smear(start, type)});
  };
  auto pick = [&](Id condition, float yes, float no) {
    const Id no_id = smear(no, type), yes_id = smear(yes, type);
    return b_.select(type, condition, yes_id, no_id);
  };
  const Id from_3 = from(512.0f / 1023.0f);
  const Id scale_3_or_2 = pick(from_3, 1023.0f / 8.0f, 1023.0f / 4.0f);
  const Id offset_3_or_2 = pick(from_3, 128.0f / 255.0f, 64.0f / 255.0f);
  const Id from_1 = from(64.0f / 1023.0f);
  const Id scale_1_or_0 = pick(from_1, 1023.0f / 2.0f, 1023.0f);
  const Id offset_1_or_0 = pick(from_1, 32.0f / 255.0f, 0.0f);
  const Id from_2 = from(128.0f / 1023.0f);
  const Id scale = b_.select(type, from_2, scale_3_or_2, scale_1_or_0);
  const Id offset = b_.select(type, from_2, offset_3_or_2, offset_1_or_0);

  const Id by_255 = b_.constant_float(1.0f / 255.0f);
  const Id steps = b_.glsl(kTrunc, type, {b_.exact(OpFMul, type, {linear, scale})});
  const Id gamma = b_.exact(count > 1 ? OpVectorTimesScalar : OpFMul, type, {steps, by_255});
  return b_.exact(OpFAdd, type, {gamma, offset});
}

}  // namespace bf_shaders::translate
