// What a pixel shader does before and after the game's program: see translation.h.
//
// Before it: the interpolators go to the registers, and the pixel's place on the screen, when the draw asks for it.
// After it: killed pixels end, the alpha test, and what the render target's format does to a color.

#include <algorithm>
#include <cstdio>

#include "translation.h"

namespace bf_shaders::translate {

namespace {

constexpr uint32_t kAlphaTestShift = 16;  // of its three bits in the flags
constexpr uint32_t kCompareNotEqual = 5, kCompareAlways = 7;

}  // namespace

void Translation::declare_pixel() {
  const ShaderAnalysis& analysis = program_.analysis;
  auto variable = [&](StorageClass storage, Id type, const char* name) {
    const Id id = b_.variable(storage, type, name);
    interface_.push_back(id);
    return id;
  };
  uint32_t location = 0;
  for (uint32_t i = 0; i < kMaxInterpolators; ++i) {
    if (!(interpolators_ >> i & 1)) continue;
    char name[32];
    std::snprintf(name, sizeof(name), "xe_in_interpolator_%u", i);
    interpolator_[i] = variable(kInput, float_[4], name);
    b_.decorate(interpolator_[i], kLocation, {location++});
    if (centroids_ >> i & 1) b_.decorate(interpolator_[i], kCentroid);
  }
  const bool needs_position = param_gen_register() != kNone;
  if (needs_position && param_gen_point_) {
    point_coordinates_ = variable(kInput, float_[2], "xe_in_point_coordinates");
    b_.decorate(point_coordinates_, kLocation, {location});
  }
  if (needs_position || (analysis.writes_color_target(0) && !early_fragment_tests())) {
    fragment_coordinates_ = variable(kInput, float_[4], "gl_FragCoord");
    b_.decorate(fragment_coordinates_, kBuiltIn, {kBuiltInFragCoord});
  }
  if (needs_position && !param_gen_point_) {
    front_facing_ = variable(kInput, bool_[1], "gl_FrontFacing");
    b_.decorate(front_facing_, kBuiltIn, {kBuiltInFrontFacing});
  }
  for (uint32_t i = 0; i < kMaxColorTargets; ++i) {
    if (!analysis.writes_color_target(i)) continue;
    char name[32];
    std::snprintf(name, sizeof(name), "xe_out_fragment_data_%u", i);
    color_[i] = variable(kOutput, float_[4], name);
    b_.decorate(color_[i], kLocation, {i});
    b_.decorate(color_[i], kInvariant);
  }
  if (analysis.writes_depth) {
    depth_ = variable(kOutput, float_[1], "gl_FragDepth");
    b_.decorate(depth_, kBuiltIn, {kBuiltInFragDepth});
  }
}

void Translation::begin_pixel() {
  if (program_.analysis.kills_pixels) {
    kill_pixel_ = b_.variable(kFunction, bool_[1], "xe_var_kill_pixel", b_.constant_bool(false));
  }
  const uint32_t position = param_gen_register();
  for (uint32_t i = 0; i < register_count_; ++i) {
    if (i == position) continue;
    const Id pointer = b_.access_chain(kFunction, registers_, {b_.constant_int(int32_t(i))});
    const bool filled = i < kMaxInterpolators && interpolator_[i];
    Id value = filled ? b_.load(interpolator_[i]) : zero_[4];
    // The vertex shader's products lost the sign of their zeros: +0 again where this program can tell it.
    if (filled && zero_signs_ && zero_signs_->inputs()[i]) value = b_.exact(OpFAdd, float_[4], {value, zero_[4]});
    b_.store(value, pointer);
  }

  if (position != kNone) {
    // The signs carry what kind of primitive this is: x is negative for a back face, y for a point, z for a line.
    // z and w are the place inside a point.
    Id scale_inverse[2];
    if (param_gen_reduced_) {
      const Id scales = system(kSystemParamGenReducedScaleInv);
      for (uint32_t i = 0; i < 2; ++i) scale_inverse[i] = b_.extract(scales, float_[1], i);
    } else {
      for (uint32_t i = 0; i < 2; ++i) scale_inverse[i] = b_.constant_float(1.0f / scale_[i]);
    }
    const Id sign_bit = b_.constant_uint(1u << 31);
    auto negative = [&](Id value) {
      const Id bits = b_.op(OpBitcast, uint_[1], {value});
      return b_.op(OpBitcast, float_[1], {b_.op(OpBitwiseXor, uint_[1], {bits, sign_bit})});
    };
    Id place[4];
    place[0] = param_gen_position(0, scale_inverse[0]);
    if (!param_gen_point_) {
      const Id back = negative(place[0]);
      const Id front = b_.load(front_facing_);
      const Id polygonal = b_.op(OpBitwiseAnd, uint_[1], {flags_, b_.constant_uint(kFlagPrimitivePolygonal)});
      const Id has_no_back = b_.op(OpIEqual, bool_[1], {polygonal, uint_0_});
      place[0] = b_.select(float_[1], b_.op(OpLogicalOr, bool_[1], {has_no_back, front}), place[0], back);
    }
    place[1] = param_gen_position(1, scale_inverse[1]);
    if (param_gen_point_) {
      place[1] = negative(place[1]);
      const Id inside = b_.glsl(kNClamp, float_[2], {b_.load(point_coordinates_), zero_[2], one_[2]});
      place[2] = b_.extract(inside, float_[1], 0);
      place[3] = b_.extract(inside, float_[1], 1);
    } else {
      const Id line = b_.select(uint_[1], flag(kFlagPrimitiveLine), sign_bit, uint_0_);
      place[2] = b_.op(OpBitcast, float_[1], {line});
      place[3] = zero_[1];
    }
    const Id value = b_.op(OpCompositeConstruct, float_[4], place);
    b_.store(value, b_.access_chain(kFunction, registers_, {b_.constant_int(int32_t(position))}));
  }

  for (const Id color : color_) {
    if (color) b_.store(zero_[4], color);
  }
  if (depth_) b_.store(zero_[1], depth_);
}

Id Translation::param_gen_position(uint32_t axis, Id scale_inverse) {
  const Id index = b_.constant_int(int32_t(axis));
  Id place = b_.glsl(kFloor, float_[1], {b_.load(b_.access_chain(kInput, fragment_coordinates_, {index}))});
  if (param_gen_texel_centre_) {
    // The middle of the pixel, less the game's own half pixel and the half of a texel it adds.
    const Id minus_1 = b_.constant_float(-1.0f), half = b_.constant_float(0.5f);
    place = b_.exact(OpFAdd, float_[1], {place, half});
    place = b_.exact(OpFMul, float_[1], {place, scale_inverse});
    place = b_.exact(OpFAdd, float_[1], {place, minus_1});
    place = b_.glsl(kFMax, float_[1], {place, zero_[1]});
  } else if (param_gen_reduced_ || scale_[axis] > 1.0f) {
    place = b_.exact(OpFMul, float_[1], {place, scale_inverse});
  }
  return b_.glsl(kFAbs, float_[1], {place});
}

void Translation::end_pixel() {
  if (kill_pixel_) {
    If killed(b_, b_.load(kill_pixel_), kSelectionNone);
    b_.put(OpKill, {});
    killed.end(false);
  }
  if (color_[0] && !early_fragment_tests()) test_alpha();
  write_colors();
}

void Translation::test_alpha() {
  b_.reserve();  // the SDK makes a block here that it does not use
  const Id uint_3 = b_.constant_uint(3);
  const Id function = b_.op(OpBitFieldUExtract, uint_[1], {flags_, b_.constant_uint(kAlphaTestShift), uint_3});
  const Id is_a_test = b_.op(OpINotEqual, bool_[1], {function, b_.constant_uint(kCompareAlways)});
  If test(b_, is_a_test, kSelectionDontFlatten);
  {
    const Id alpha = b_.load(b_.access_chain(kOutput, color_[0], {b_.constant_int(3)}));
    const Id reference = system(kSystemAlphaTestReference);
    // Not equal is also true for a NaN, so it is a test of its own.
    const Id is_not_equal = b_.op(OpIEqual, bool_[1], {function, b_.constant_uint(kCompareNotEqual)});
    If not_equal(b_, is_not_equal, kSelectionDontFlatten, 1, 2);
    const Id differs = b_.op(OpFUnordNotEqual, bool_[1], {alpha, reference});
    not_equal.begin_else();
    constexpr Op kCompares[] = {OpFOrdLessThan, OpFOrdEqual, OpFOrdGreaterThan};
    Id any = 0;
    for (uint32_t i = 0; i < 3; ++i) {
      const Id asked = test_bits(function, 1u << i);
      const Id holds = b_.op(kCompares[i], bool_[1], {alpha, reference});
      const Id passes = b_.op(OpLogicalAnd, bool_[1], {holds, asked});
      any = i ? b_.op(OpLogicalOr, bool_[1], {any, passes}) : passes;
    }
    not_equal.end();
    const Id passes = not_equal.phi(differs, any);
    If fails(b_, not_(passes), kSelectionDontFlatten);
    b_.put(OpKill, {});
    fails.end(false);
  }
  test.end();
}

void Translation::write_colors() {
  for (uint32_t i = 0; i < kMaxColorTargets; ++i) {
    if (!color_[i]) continue;
    Id color = b_.load(color_[i]);
    // The target's exponent bias. A negative one asks for the range of the console's format as well.
    const Id bias = system(kSystemColorExpBias, i);
    color = b_.exact(OpVectorTimesScalar, float_[4], {color, b_.glsl(kFAbs, float_[1], {bias})});
    const Id clamps = b_.op(OpFOrdLessThan, bool_[1], {bias, zero_[1]});
    const Id number = b_.select(float_[4], b_.op(OpIsNan, bool_[4], {color}), zero_[4], color);
    const Id limits = system(kSystemColorClamp, i);
    Id limit[4];
    for (uint32_t k = 0; k < 4; ++k) limit[k] = b_.extract(limits, float_[1], k);
    const Id low = b_.op(OpCompositeConstruct, float_[4], {limit[0], limit[0], limit[0], limit[1]});
    const Id high = b_.op(OpCompositeConstruct, float_[4], {limit[2], limit[2], limit[2], limit[3]});
    const Id clamped = b_.glsl(kFClamp, float_[4], {number, low, high});
    color = b_.select(float_[4], b_.smear(clamps, bool_[4]), clamped, color);

    Id rgb = b_.swizzle(float_[3], color, {0, 1, 2});
    If gamma(b_, test_bits(flags_, kFlagColor0ToGamma << i), kSelectionDontFlatten);
    const Id rgb_gamma = linear_to_gamma(rgb, false);
    gamma.end();
    rgb = gamma.phi(rgb_gamma, rgb);
    b_.store(b_.op(OpVectorShuffle, float_[4], {rgb, color, 0, 1, 2, 6}), color_[i]);
  }
}

}  // namespace bf_shaders::translate
