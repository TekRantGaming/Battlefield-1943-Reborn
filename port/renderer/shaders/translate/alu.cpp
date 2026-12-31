// The ALU instructions: see translation.h. Each has a vector operation on up to three operands and a scalar one, whose
// result also stays in the previous scalar.
//
// On the console 0 times anything is 0, also times infinity or NaN. So a product of two different values is tested for
// a factor of 0. A value times itself needs no test.
//
// The cards of AMD have a multiply with this rule. Their drivers take it for one form of a product (native_product), when
// they may choose the sign of its zero. Where something can tell that sign (zero_sign.h) the product is tested as ever.

#include <bit>
#include <cfloat>
#include <limits>

#include "../matched.h"
#include "translation.h"

namespace bf_shaders::translate {

namespace {

constexpr float kInfinity = std::numeric_limits<float>::infinity();

// The comparisons of the vector and scalar operations that have one.
Op Comparison(Vector v) {
  switch (v) {
    case Vector::kMin: return OpFOrdLessThan;
    case Vector::kSeq: case Vector::kCndEq: case Vector::kSetpEqPush: case Vector::kKillEq: return OpFOrdEqual;
    case Vector::kSgt: case Vector::kCndGt: case Vector::kSetpGtPush: case Vector::kKillGt: return OpFOrdGreaterThan;
    case Vector::kSne: case Vector::kSetpNePush: case Vector::kKillNe: return OpFUnordNotEqual;
    default: return OpFOrdGreaterThanEqual;
  }
}

Op Comparison(Scalar s) {
  switch (s) {
    case Scalar::kMins: return OpFOrdLessThan;
    case Scalar::kSeqs: case Scalar::kSetpEq: case Scalar::kKillsEq: case Scalar::kKillsOne: return OpFOrdEqual;
    case Scalar::kSgts: case Scalar::kSetpGt: case Scalar::kKillsGt: return OpFOrdGreaterThan;
    case Scalar::kSnes: case Scalar::kSetpNe: case Scalar::kKillsNe: return OpFUnordNotEqual;
    default: return OpFOrdGreaterThanEqual;
  }
}

}  // namespace

void Translation::alu(const AluInstruction& i) {
  if (i.is_nop()) return;
  set_instruction_predicate(i.predicated, i.condition);
  // Both operations read the registers as they were before the instruction.
  bool vector_sets_predicate = false, scalar_sets_predicate = false;
  const Id vector = vector_operation(i, vector_sets_predicate);
  Id scalar = scalar_operation(i, scalar_sets_predicate);
  if (scalar) {
    masked_store(scalar, previous_scalar_);
  } else if (i.scalar_result.used_write_mask()) {
    scalar = b_.load(previous_scalar_);
  }
  store_result(i.vector_result, vector);
  store_result(i.scalar_result, scalar);

  // A register with the shadow map's samples loses them when something else is written there.
  for (const Result* r : {&i.vector_result, &i.scalar_result}) {
    if (soft_shadow_register_ != kNone && r->target == Target::kRegister && r->used_write_mask() &&
        (r->address != Address::kAbsolute || r->index == soft_shadow_register_)) {
      soft_shadow_register_ = kNone;
    }
  }
  if (vector_sets_predicate || scalar_sets_predicate) {
    exec_predicate_written_ = true;
    close_instruction_predicate();
  }
}

Id Translation::zero_if_a_factor_is_zero(Id product, Id a_absolute, Id b_absolute, uint32_t finite) {
  const Id smaller = b_.glsl(kNMin, float_[1], {a_absolute, b_absolute});
  if (finite) b_.name(smaller, TestMark(&finite, 1).c_str());
  return b_.select(float_[1], b_.op(OpFOrdEqual, bool_[1], {smaller, zero_[1]}), zero_[1], product);
}

uint32_t Translation::finite_factors(uint32_t component) const {
  if (!marks_ || (marks_->signs.told(place_) & (ZeroSigns::kScalar - 1))) return 0;
  return (marks_->finite.vector(place_, 0) >> component & 1) | (marks_->finite.vector(place_, 1) >> component & 1) << 1;
}

uint32_t Translation::finite_scalar_factors() const {
  return !marks_ || (marks_->signs.told(place_) & ZeroSigns::kScalar) ? 0 : marks_->finite.scalar(place_);
}

// Each factor is 0 where the other one is, so that neither infinity nor NaN is multiplied by 0.
Id Translation::native_product(Id a, Id b) {
  const Id type = b_.type_of(a);
  const uint32_t count = b_.type_components(type);
  if (config_.zero_products == ZeroProducts::kMinusZero) {
    // For the tests: the worst that a driver may make of it.
    const Id smaller = b_.glsl(kNMin, type, {b_.glsl(kFAbs, type, {a}), b_.glsl(kFAbs, type, {b})});
    const Id is_zero = b_.op(OpFOrdEqual, bool_[count], {smaller, zero_[count]});
    return b_.select(type, is_zero, smear(-0.0f, type), b_.exact(OpFMul, type, {a, b}));
  }
  const Id a_or_0 = b_.select(type, b_.op(OpFOrdEqual, bool_[count], {b, zero_[count]}), zero_[count], a);
  const Id b_or_0 = b_.select(type, b_.op(OpFOrdEqual, bool_[count], {a, zero_[count]}), zero_[count], b);
  return b_.exact(OpFMul, type, {a_or_0, b_or_0}, true);
}

// The pixel goes on, as the derivatives of its neighbours need it, and is thrown away at the end.
void Translation::kill_pixel(Id condition) {
  if (const Id mask = lane_mask()) condition = b_.op(OpLogicalAnd, bool_[1], {condition, mask});
  If kill(b_, condition, kSelectionNone);
  if (kill_pixel_) masked_store(b_.constant_bool(true), kill_pixel_);
  kill.end();
}

// The used components of the result, in order. 0 when nothing is used.
Id Translation::vector_operation(const AluInstruction& i, bool& predicate_written) {
  const uint32_t used = i.vector_result.used_result_components();
  if (!used && !i.vector_sets_predicate() && !i.vector_kills() && i.vector != Vector::kMaxA) return 0;
  const uint32_t count = uint32_t(std::popcount(used));
  Id storage[3] = {};
  for (uint32_t k = 0; k < (i.vector == Vector::kCube ? 1 : i.vector_operand_count); ++k) {
    storage[k] = load_operand(i.vector_operands[k]);
  }
  const Id type = float_[count];
  auto operand = [&](uint32_t k, uint32_t mask) { return components(storage[k], i.vector_operands[k], mask); };
  const uint32_t same = i.vector_operand_count >= 2 ? i.vector_operands[0].same_components(i.vector_operands[1]) : 0;
  const Op compare = Comparison(i.vector);

  switch (i.vector) {
    case Vector::kAdd: {
      const Id b = operand(1, used), a = operand(0, used);
      return b_.exact(OpFAdd, type, {a, b});
    }

    case Vector::kMul:
    case Vector::kMad: {
      const Id a = operand(0, used), b = operand(1, used);
      const uint32_t different = used & ~same;
      const bool native = different && native_products(false);
      Id result = native ? native_product(a, b) : b_.exact(OpFMul, type, {a, b});
      if (different && !native) {
        // The test for a factor of 0, for the components that can have one.
        const uint32_t different_count = uint32_t(std::popcount(different));
        const Id different_type = float_[different_count];
        Id factors[2] = {a, b}, product = result;
        if (different != used) {
          uint32_t places[4], n = 0, place = 0;
          for (uint32_t c = 0; c < 4; ++c) {
            if (!(used >> c & 1)) continue;
            if (different >> c & 1) places[n++] = place;
            ++place;
          }
          const std::span picked(places, n);
          for (Id& factor : factors) factor = b_.swizzle(different_type, factor, picked);
          product = b_.swizzle(different_type, product, picked);
        }
        for (uint32_t k = 0; k < 2; ++k) factors[k] = absolute(factors[k], i.vector_operands[k]);
        const Id smaller = b_.glsl(kNMin, different_type, {factors[0], factors[1]});
        uint32_t finite[4] = {}, any = 0, n = 0;
        for (uint32_t c = 0; c < 4; ++c) {
          if (different >> c & 1) any |= finite[n++] = finite_factors(c);
        }
        if (any) b_.name(smaller, TestMark(finite, n).c_str());
        const Id is_zero = b_.op(OpFOrdEqual, bool_[different_count], {smaller, zero_[different_count]});
        product = b_.select(different_type, is_zero, zero_[different_count], product);
        if (different == used) {
          result = product;
        } else if (different_count > 1) {
          uint32_t operands[6] = {result, product}, n = 0, next = count;
          for (uint32_t c = 0; c < 4; ++c) {
            if (!(used >> c & 1)) continue;
            operands[2 + n] = different >> c & 1 ? next++ : n;
            ++n;
          }
          result = b_.op(OpVectorShuffle, type, std::span(operands, 2 + n));
        } else {
          result = b_.insert(product, result, type, uint32_t(std::popcount(used & (different - 1))));
        }
      }
      if (i.vector == Vector::kMad) result = b_.exact(OpFAdd, type, {result, operand(2, used)});
      return result;
    }

    case Vector::kMax:
    case Vector::kMin:
    case Vector::kMaxA: {
      const bool to_address = i.vector == Vector::kMaxA;
      const Id a = operand(0, used | (to_address ? 0b1000 : 0));
      Id a_w = 0;
      if (to_address) {
        const uint32_t a_count = b_.components(a);
        a_w = a_count > 1 ? b_.extract(a, float_[1], a_count - 1) : a;
        const Id highest = b_.constant_float(255.0f), lowest = b_.constant_float(-256.0f);
        const Id half = b_.constant_float(0.5f);
        const Id rounded = b_.glsl(kFloor, float_[1], {b_.exact(OpFAdd, float_[1], {a_w, half})});
        const Id address = b_.glsl(kNClamp, float_[1], {rounded, lowest, highest});
        masked_store(b_.op(OpConvertFToS, int_[1], {address}), address_register_);
      }
      if (!used) return 0;
      const uint32_t identical = same & used;
      // `a` without the w that only the address needed.
      Id a_used = a;
      if (to_address && !(used & 0b1000) && (identical == used || !identical)) {
        const uint32_t in_order[4] = {0, 1, 2, 3};
        a_used = b_.swizzle(type, a, std::span(in_order, count));
      }
      if (identical == used) return a_used;
      const Id b = operand(1, used);
      if (!identical) return b_.select(type, b_.op(compare, bool_[count], {a_used, b}), a_used, b);
      Id result[4];
      for (uint32_t c = 0, n = 0; c < 4; ++c) {
        if (!(used >> c & 1)) continue;
        Id component = c == 3 && a_w ? a_w : b_.extract(a, float_[1], n);
        if (!(identical >> c & 1)) {
          const Id other = b_.extract(b, float_[1], n);
          component = b_.select(float_[1], b_.op(compare, bool_[1], {component, other}), component, other);
        }
        result[n++] = component;
      }
      return b_.op(OpCompositeConstruct, type, std::span(result, count));
    }

    case Vector::kSeq:
    case Vector::kSgt:
    case Vector::kSge:
    case Vector::kSne: {
      const Id b = operand(1, used), a = operand(0, used);
      const Id result = b_.select(type, b_.op(compare, bool_[count], {a, b}), one_[count], zero_[count]);
      // The comparison of the shadow map's samples with the pixel's own depth, made soft.
      if (soft_shadow_register_ != kNone && (i.vector == Vector::kSgt || i.vector == Vector::kSge)) {
        const bool samples_0 = is_soft_shadow_tap(i.vector_operands[0]);
        const bool samples_1 = is_soft_shadow_tap(i.vector_operands[1]);
        if (samples_0 != samples_1) return soft_shadow(operand(samples_0 ? 1 : 0, 0b0001), samples_0, result, count);
      }
      return result;
    }

    case Vector::kFrc: return b_.glsl(kFract, type, {operand(0, used)});
    case Vector::kTrunc: return b_.glsl(kTrunc, type, {operand(0, used)});
    case Vector::kFloor: return b_.glsl(kFloor, type, {operand(0, used)});

    case Vector::kCndEq:
    case Vector::kCndGe:
    case Vector::kCndGt: {
      const Id no = operand(2, used), yes = operand(1, used), a = operand(0, used);
      return b_.select(type, b_.op(compare, bool_[count], {a, zero_[count]}), yes, no);
    }

    case Vector::kDp4:
    case Vector::kDp3:
    case Vector::kDp2Add: {
      const uint32_t terms = i.vector == Vector::kDp4 ? 4 : i.vector == Vector::kDp3 ? 3 : 2;
      const uint32_t mask = (1u << terms) - 1;
      const Id a = operand(0, mask), b = operand(1, mask);
      Id result = 0;
      for (uint32_t c = 0; c < terms; ++c) {
        const Id a_c = b_.extract(a, float_[1], c), b_c = b_.extract(b, float_[1], c);
        const bool different = !(same >> c & 1), native = different && native_products(false);
        Id product = native ? native_product(a_c, b_c) : b_.exact(OpFMul, float_[1], {a_c, b_c});
        if (different && !native) {
          const Id b_absolute = absolute(b_c, i.vector_operands[1]), a_absolute = absolute(a_c, i.vector_operands[0]);
          product = zero_if_a_factor_is_zero(product, a_absolute, b_absolute, finite_factors(c));
        }
        result = c ? b_.exact(OpFAdd, float_[1], {result, product}) : product;
      }
      if (i.vector == Vector::kDp2Add) result = b_.exact(OpFAdd, float_[1], {result, operand(2, 0b0001)});
      return result;
    }

    case Vector::kCube: return cube(i, operand(0, 0b1101), used);

    case Vector::kMax4: {
      uint32_t left = 0;
      for (uint32_t c = 0; c < 4; ++c) left |= 1u << i.vector_operands[0].component(c);
      const Id a = modify(storage[0], i.vector_operands[0]);
      Id result = 0;
      for (uint32_t c = 0; c < 4; ++c) {
        if (!(left >> c & 1)) continue;
        const Id component = b_.extract(a, float_[1], c);
        result = result ? b_.glsl(kNMax, float_[1], {result, component}) : component;
      }
      return result;
    }

    case Vector::kSetpEqPush:
    case Vector::kSetpNePush:
    case Vector::kSetpGtPush:
    case Vector::kSetpGePush: {
      // The predicate from the w components, a counter from the x components.
      Id a = operand(0, used ? 0b1001 : 0b1000);
      const Id a_w = used ? b_.extract(a, float_[1], 1) : a;
      const Id b = operand(1, used ? 0b1001 : 0b1000);
      const Id b_w = used ? b_.extract(b, float_[1], 1) : b;
      auto both = [&](Id first, Id second) {
        const Id second_holds = b_.op(compare, bool_[1], {second, zero_[1]});
        const Id first_is_zero = b_.op(OpFOrdEqual, bool_[1], {first, zero_[1]});
        return b_.op(OpLogicalAnd, bool_[1], {first_is_zero, second_holds});
      };
      masked_store(both(a_w, b_w), predicate_);
      predicate_written = true;
      if (!used) return 0;
      const Id a_x = b_.extract(a, float_[1], 0), b_x = b_.extract(b, float_[1], 0);
      const Id condition = both(a_x, b_x);
      const Id counter = b_.select(float_[1], condition, b_.constant_float(-1.0f), a_x);
      return b_.exact(OpFAdd, float_[1], {counter, one_[1]});
    }

    case Vector::kKillEq:
    case Vector::kKillGt:
    case Vector::kKillGe:
    case Vector::kKillNe: {
      const Id b = operand(1, 0b1111), a = operand(0, 0b1111);
      kill_pixel(b_.op(OpAny, bool_[1], {b_.op(compare, bool_[4], {a, b})}));
      return zero_[1];
    }

    case Vector::kDst: {
      // (1, a.y * b.y, a.z, b.w).
      const Id a = used & 0b0110 ? operand(0, used & 0b0110) : 0;
      const Id b = used & 0b1010 ? operand(1, used & 0b1010) : 0;
      Id y = 0;
      if (used & 0b0010) {
        const Id a_y = used & 0b0100 ? b_.extract(a, float_[1], 0) : a;
        const Id b_y = used & 0b1000 ? b_.extract(b, float_[1], 0) : b;
        const bool different = !(same & 0b0010), native = different && native_products(false);
        y = native ? native_product(a_y, b_y) : b_.exact(OpFMul, float_[1], {a_y, b_y});
        if (different && !native) {
          const Id b_absolute = absolute(b_y, i.vector_operands[1]), a_absolute = absolute(a_y, i.vector_operands[0]);
          y = zero_if_a_factor_is_zero(y, a_absolute, b_absolute, finite_factors(1));
        }
      }
      Id result[4];
      uint32_t n = 0;
      if (used & 0b0001) result[n++] = one_[1];
      if (used & 0b0010) result[n++] = y;
      if (used & 0b0100) result[n++] = used & 0b0010 ? b_.extract(a, float_[1], 1) : a;
      if (used & 0b1000) result[n++] = used & 0b0010 ? b_.extract(b, float_[1], 1) : b;
      return n == 1 ? result[0] : b_.op(OpCompositeConstruct, type, std::span(result, n));
    }
  }
  return 0;
}

// The face of a cube a direction goes through, and the place on it: (t, s, twice the major axis, the face).
Id Translation::cube(const AluInstruction& i, Id operand, uint32_t used) {
  Id axis[3], size[3], negative[3] = {};
  for (uint32_t k = 0; k < 3; ++k) axis[k] = b_.extract(operand, float_[1], (k + 1) % 3);
  const bool sized = i.vector_operands[0].absolute && !i.vector_operands[0].negated;
  for (uint32_t k = 0; k < 3; ++k) size[k] = sized ? axis[k] : b_.glsl(kFAbs, float_[1], {axis[k]});
  auto negate = [&](uint32_t k) { negative[k] = b_.exact(OpFNegate, float_[1], {axis[k]}); };
  if (used & 0b0001) negate(1);
  if (used & 0b0010) {
    negate(0);
    negate(2);
  }
  auto at_least = [&](uint32_t a, uint32_t b) {
    return b_.op(OpFOrdGreaterThanEqual, bool_[1], {size[a], size[b]});
  };
  auto is_negative = [&](uint32_t k) { return b_.op(OpFOrdLessThan, bool_[1], {axis[k], zero_[1]}); };
  auto face = [&](Id is_below, float below, float above) {
    const Id above_id = b_.constant_float(above), below_id = b_.constant_float(below);
    return b_.select(float_[1], is_below, below_id, above_id);
  };

  Id by_z[4] = {}, by_y[4] = {}, by_x[4] = {}, by_y_or_x[4] = {};
  const Id z_over_y = at_least(2, 1), z_over_x = at_least(2, 0);
  If z_major(b_, b_.op(OpLogicalAnd, bool_[1], {z_over_x, z_over_y}), kSelectionNone);
  by_z[0] = negative[1];
  by_z[2] = axis[2];
  if (used & 0b1010) {
    const Id below = is_negative(2);
    if (used & 0b0010) by_z[1] = b_.select(float_[1], below, negative[0], axis[0]);
    if (used & 0b1000) by_z[3] = face(below, 5.0f, 4.0f);
  }
  z_major.begin_else();
  {
    If y_major(b_, at_least(1, 0), kSelectionNone);
    by_y[1] = axis[0];
    by_y[2] = axis[1];
    if (used & 0b1001) {
      const Id below = is_negative(1);
      if (used & 0b0001) by_y[0] = b_.select(float_[1], below, negative[2], axis[2]);
      by_y[3] = face(below, 3.0f, 2.0f);
    }
    y_major.begin_else();
    by_x[0] = negative[1];
    by_x[2] = axis[0];
    if (used & 0b1010) {
      const Id below = is_negative(0);
      if (used & 0b0010) by_x[1] = b_.select(float_[1], below, axis[2], negative[2]);
      if (used & 0b1000) by_x[3] = face(below, 1.0f, 0.0f);
    }
    y_major.end();
    for (uint32_t c = 0; c < 4; ++c) {
      if (used >> c & 1) by_y_or_x[c] = y_major.phi(by_y[c], by_x[c]);
    }
  }
  z_major.end();
  Id result[4];
  uint32_t n = 0, major = 0;
  for (uint32_t c = 0; c < 4; ++c) {
    if (!(used >> c & 1)) continue;
    if (c == 2) major = n;
    result[n++] = z_major.phi(by_z[c], by_y_or_x[c]);
  }
  if (used & 0b0100) result[major] = b_.exact(OpFMul, float_[1], {b_.constant_float(2.0f), result[major]});
  return n == 1 ? result[0] : b_.op(OpCompositeConstruct, float_[n], std::span(result, n));
}

// 0 for the operation that keeps the previous scalar.
Id Translation::scalar_operation(const AluInstruction& i, bool& predicate_written) {
  Id storage[2] = {};
  for (uint32_t k = 0; k < i.scalar_operand_count; ++k) storage[k] = load_operand(i.scalar_operands[k]);
  const Id type = float_[1];
  const Operand& first = i.scalar_operands[0];
  auto x = [&](uint32_t k = 0) { return components(storage[k], i.scalar_operands[k], 0b0001); };
  const Op compare = Comparison(i.scalar);
  auto is_equal = [&](Id a, Id b) { return b_.op(OpFOrdEqual, bool_[1], {a, b}); };
  // `value`, or `other` when it is `bad`.
  auto replace = [&](Id value, float bad, float other) {
    const Id other_id = b_.constant_float(other), bad_id = b_.constant_float(bad);
    return b_.select(type, is_equal(value, bad_id), other_id, value);
  };
  // Infinity becomes 0 with its sign.
  auto flush_infinity = [&](Id value) {
    value = b_.select(type, is_equal(value, b_.constant_float(kInfinity)), zero_[1], value);
    const Id bits = b_.op(OpBitcast, uint_[1], {value});
    const Id minus_zero = b_.constant_uint(0x80000000);
    const Id is_below = is_equal(value, b_.constant_float(-kInfinity));
    return b_.op(OpBitcast, type, {b_.select(uint_[1], is_below, minus_zero, bits)});
  };
  auto set_predicate = [&](Id value) {
    masked_store(value, predicate_);
    predicate_written = true;
  };

  switch (i.scalar) {
    case Scalar::kAdds:
    case Scalar::kSubs: {
      Id a, b;
      scalar_pair(storage[0], first, a, b);
      return b_.exact(i.scalar == Scalar::kAdds ? OpFAdd : OpFSub, type, {a, b});
    }
    case Scalar::kAddsPrev:
    case Scalar::kSubsPrev: {
      const Id previous = b_.load(previous_scalar_);
      return b_.exact(i.scalar == Scalar::kAddsPrev ? OpFAdd : OpFSub, type, {x(), previous});
    }
    case Scalar::kMuls: {
      Id a, b;
      scalar_pair(storage[0], first, a, b);
      if (a != b && native_products(true)) return native_product(a, b);
      const Id product = b_.exact(OpFMul, type, {a, b});
      if (a == b) return product;
      const Id b_absolute = absolute(b, first), a_absolute = absolute(a, first);
      return zero_if_a_factor_is_zero(product, a_absolute, b_absolute, finite_scalar_factors());
    }
    case Scalar::kMulsPrev: {
      const Id a = x(), previous = b_.load(previous_scalar_);
      if (native_products(true)) return native_product(a, previous);
      const Id product = b_.exact(OpFMul, type, {a, previous});
      const Id previous_absolute = b_.glsl(kFAbs, type, {previous});
      return zero_if_a_factor_is_zero(product, absolute(a, first), previous_absolute, finite_scalar_factors());
    }
    case Scalar::kMulsPrev2: {
      // a times the previous scalar, or the lowest number when that is it already, when either is infinite or not a
      // number, or when b is not above 0.
      const Id previous = b_.load(previous_scalar_);
      const Id lowest = b_.constant_float(-FLT_MAX);
      Id condition = b_.op(OpFUnordNotEqual, bool_[1], {previous, lowest});
      const Id previous_absolute = b_.glsl(kFAbs, type, {previous});
      auto and_not_below_lowest = [&](Id negative) {
        const Id finite = b_.op(OpFOrdGreaterThanEqual, bool_[1], {negative, lowest});
        condition = b_.op(OpLogicalAnd, bool_[1], {condition, finite});
      };
      and_not_below_lowest(b_.exact(OpFNegate, type, {previous_absolute}));
      const Id b = components(storage[0], first, 0b0010);
      Id b_negative = b;
      if (!first.absolute) b_negative = b_.glsl(kFAbs, type, {b_negative});
      if (!first.absolute || !first.negated) b_negative = b_.exact(OpFNegate, type, {b_negative});
      and_not_below_lowest(b_negative);
      condition = b_.op(OpLogicalAnd, bool_[1], {condition, b_.op(OpFOrdGreaterThan, bool_[1], {b, zero_[1]})});
      If multiply(b_, condition, kSelectionNone);
      const Id a = first.component(0) != first.component(1) ? x() : b;
      Id product = b_.exact(OpFMul, type, {a, previous});
      product = zero_if_a_factor_is_zero(product, absolute(a, first), previous_absolute);
      multiply.end();
      return multiply.phi(product, lowest);
    }

    case Scalar::kMaxs:
    case Scalar::kMins:
    case Scalar::kMaxAs:
    case Scalar::kMaxAsf: {
      Id a, b;
      scalar_pair(storage[0], first, a, b);
      if (i.scalar == Scalar::kMaxAs || i.scalar == Scalar::kMaxAsf) {
        const Id value =
            i.scalar == Scalar::kMaxAs ? b_.exact(OpFAdd, type, {a, b_.constant_float(0.5f)}) : a;
        const Id highest = b_.constant_float(255.0f), lowest = b_.constant_float(-256.0f);
        const Id address = b_.glsl(kNClamp, type, {b_.glsl(kFloor, type, {value}), lowest, highest});
        masked_store(b_.op(OpConvertFToS, int_[1], {address}), address_register_);
      }
      return a == b ? a : b_.select(type, b_.op(compare, bool_[1], {a, b}), a, b);
    }

    case Scalar::kSeqs:
    case Scalar::kSgts:
    case Scalar::kSges:
    case Scalar::kSnes: return b_.select(type, b_.op(compare, bool_[1], {x(), zero_[1]}), one_[1], zero_[1]);

    case Scalar::kFrcs: return b_.glsl(kFract, type, {x()});
    case Scalar::kTruncs: return b_.glsl(kTrunc, type, {x()});
    case Scalar::kFloors: return b_.glsl(kFloor, type, {x()});
    case Scalar::kExp: return b_.glsl(kExp2, type, {x()});
    case Scalar::kLog: return b_.glsl(kLog2, type, {x()});
    case Scalar::kRsq: return b_.glsl(kInverseSqrt, type, {x()});
    case Scalar::kSqrt: return b_.glsl(kSqrt, type, {x()});
    case Scalar::kSin: return b_.glsl(kSin, type, {x()});
    case Scalar::kCos: return b_.glsl(kCos, type, {x()});
    // The forms that clamp infinity to the largest number, and those that make it 0.
    case Scalar::kLogc: return replace(b_.glsl(kLog2, type, {x()}), -kInfinity, -FLT_MAX);
    case Scalar::kRcpc:
      return replace(replace(b_.exact(OpFDiv, type, {one_[1], x()}), -kInfinity, -FLT_MAX), kInfinity, FLT_MAX);
    case Scalar::kRsqc:
      return replace(replace(b_.glsl(kInverseSqrt, type, {x()}), -kInfinity, -FLT_MAX), kInfinity, FLT_MAX);
    case Scalar::kRcpf: return flush_infinity(b_.exact(OpFDiv, type, {one_[1], x()}));
    case Scalar::kRsqf: return flush_infinity(b_.glsl(kInverseSqrt, type, {x()}));
    case Scalar::kRcp: return b_.exact(OpFDiv, type, {one_[1], x()});

    case Scalar::kSetpEq:
    case Scalar::kSetpNe:
    case Scalar::kSetpGt:
    case Scalar::kSetpGe: {
      const Id predicate = b_.op(compare, bool_[1], {x(), zero_[1]});
      set_predicate(predicate);
      return b_.select(type, predicate, zero_[1], one_[1]);
    }
    case Scalar::kSetpInv: {
      const Id a = x(), predicate = is_equal(a, one_[1]);
      set_predicate(predicate);
      const Id other = b_.select(type, is_equal(a, zero_[1]), one_[1], a);
      return b_.select(type, predicate, zero_[1], other);
    }
    case Scalar::kSetpPop: {
      const Id less = b_.exact(OpFSub, type, {x(), one_[1]});
      const Id predicate = b_.op(OpFOrdLessThanEqual, bool_[1], {less, zero_[1]});
      set_predicate(predicate);
      return b_.select(type, predicate, zero_[1], less);
    }
    case Scalar::kSetpClr:
      // As the SDK does it: what follows in the exec is not told that the predicate changed.
      masked_store(b_.constant_bool(false), predicate_);
      return b_.constant_float(FLT_MAX);
    case Scalar::kSetpRstr: {
      const Id a = x(), predicate = is_equal(a, zero_[1]);
      set_predicate(predicate);
      return b_.select(type, predicate, zero_[1], a);
    }

    case Scalar::kKillsEq:
    case Scalar::kKillsGt:
    case Scalar::kKillsGe:
    case Scalar::kKillsNe:
    case Scalar::kKillsOne:
      kill_pixel(b_.op(compare, bool_[1], {x(), i.scalar == Scalar::kKillsOne ? one_[1] : zero_[1]}));
      return zero_[1];

    // A constant and a register.
    case Scalar::kMulsc0:
    case Scalar::kMulsc1: {
      const Id a = x(0), b = x(1);
      const bool different = !(first.same_components(i.scalar_operands[1]) & 1);
      if (different && native_products(true)) return native_product(a, b);
      const Id product = b_.exact(OpFMul, type, {a, b});
      if (!different) return product;
      const Id b_absolute = absolute(b, i.scalar_operands[1]), a_absolute = absolute(a, first);
      return zero_if_a_factor_is_zero(product, a_absolute, b_absolute, finite_scalar_factors());
    }
    case Scalar::kAddsc0:
    case Scalar::kAddsc1:
    case Scalar::kSubsc0:
    case Scalar::kSubsc1: {
      const bool add = i.scalar == Scalar::kAddsc0 || i.scalar == Scalar::kAddsc1;
      const Id b = x(1), a = x(0);
      return b_.exact(add ? OpFAdd : OpFSub, type, {a, b});
    }
    case Scalar::kRetainPrev: break;
  }
  return 0;
}

}  // namespace bf_shaders::translate
