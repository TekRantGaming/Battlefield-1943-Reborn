// What a vertex shader does before and after the game's program: see translation.h.
//
// Before it: the number of the guest vertex goes to r0.x, from where the program fetches the vertex itself. After it:
// the guest's position becomes the host's, bad positions are clipped, and a point or a rectangle becomes a strip of
// two triangles.

#include <bit>
#include <cstdio>

#include "../modification.h"
#include "translation.h"

namespace bf_shaders::translate {

namespace {

constexpr uint32_t kVertexIndexMask = 0xFFFFFF;  // the guest's indices have 24 bits
constexpr float kNanClipDistance = 1.0e6f;
// Members of the output block.
constexpr int32_t kPosition = 0, kClipDistance = 1;
// Components of the export of point size, edge flag and vertex kill.
constexpr uint32_t kWritesPointSize = 1, kWritesVertexKill = 4;

}  // namespace

void Translation::declare_vertex() {
  vertex_index_ = b_.variable(kInput, int_[1], "gl_VertexIndex");
  b_.decorate(vertex_index_, kBuiltIn, {kBuiltInVertexIndex});
  interface_.push_back(vertex_index_);
  uint32_t location = 0;
  auto output = [&](Id type, const char* name) {
    const Id id = b_.variable(kOutput, type, name);
    b_.decorate(id, kLocation, {location++});
    b_.decorate(id, kInvariant);
    interface_.push_back(id);
    return id;
  };
  for (uint32_t i = 0; i < kMaxInterpolators; ++i) {
    if (!(interpolators_ >> i & 1)) continue;
    char name[32];
    std::snprintf(name, sizeof(name), "xe_out_interpolator_%u", i);
    interpolator_[i] = output(float_[4], name);
  }
  if (point_parameters_ && host_type_ == kHostPointListAsTriangleStrip) {
    point_coordinates_ = output(float_[2], "xe_out_point_coordinates");
  } else if (point_parameters_) {
    point_size_ = output(float_[1], "xe_out_point_size");
  }

  Id members[2] = {float_[4]};
  if (nan_clip_) {
    b_.capability(kCapabilityClipDistance);
    members[1] = b_.type_array(float_[1], b_.constant_uint(1), false);
    b_.decorate(members[1], kArrayStride, {4});
  }
  const Id type = b_.type_struct(std::span(members, nan_clip_ ? 2 : 1), "gl_PerVertex");
  b_.member_name(type, kPosition, "gl_Position");
  b_.decorate_member(type, kPosition, kBuiltIn, {kBuiltInPosition});
  if (nan_clip_) {
    b_.member_name(type, kClipDistance, "gl_ClipDistance");
    b_.decorate_member(type, kClipDistance, kBuiltIn, {kBuiltInClipDistance});
  }
  b_.decorate(type, kBlock);
  per_vertex_ = b_.variable(kOutput, type, "");
  b_.decorate(per_vertex_, kInvariant);
  interface_.push_back(per_vertex_);
}

void Translation::begin_vertex() {
  if (program_.analysis.writes_point_size_edge_flag_kill_vertex & (kWritesPointSize | kWritesVertexKill)) {
    // A point size below zero is the draw's own.
    const Id none = b_.constant_composite(float_[3], {b_.constant_float(-1.0f), zero_[1], zero_[1]});
    point_size_edge_flag_kill_vertex_ =
        b_.variable(kFunction, float_[3], "xe_var_point_size_edge_flag_kill_vertex", none);
  }
  for (uint32_t i = 0; i < register_count_; ++i) {
    b_.store(zero_[4], b_.access_chain(kFunction, registers_, {b_.constant_int(int32_t(i))}));
  }
  for (uint32_t i = 0; i < kMaxInterpolators; ++i) {
    if (interpolator_[i]) b_.store(zero_[4], interpolator_[i]);
  }
  if (!register_count_) return;

  Id index = b_.op(OpBitcast, uint_[1], {b_.load(vertex_index_)});
  // The last vertex of a line loop is the first one again.
  const Id closing = system(kSystemLineLoopClosingIndex);
  index = b_.select(uint_[1], b_.op(OpINotEqual, bool_[1], {index, closing}), index, uint_0_);
  if (host_type_ == kHostVertex) {
    index = endian_swap(index, system(kSystemIndexEndian));
  } else {
    // Four vertices of the strip for each guest primitive.
    index = b_.op(OpShiftRightLogical, uint_[1], {index, b_.constant_uint(2)});
    if (rectangle_) {
      const Id uint_3 = b_.constant_uint(3);
      const Id corner = b_.load(rectangle_vertex_);
      index = b_.op(OpIAdd, uint_[1], {b_.op(OpIMul, uint_[1], {index, uint_3}), corner});
    }
    index = load_strip_vertex_index(index);
  }
  store_vertex_index(index);
}

// The index buffer's entry for a primitive made into a strip, when the draw has one: the host's own index only counts
// the strips' vertices then.
Id Translation::load_strip_vertex_index(Id index) {
  If indexed(b_, flag(kFlagIndexLoad), kSelectionDontFlatten);
  Id loaded;
  {
    const Id is_32_bit = flag(kFlagIndexLoad32Bit);
    const Id member = b_.constant_int(kSystemIndexLoadAddress);
    const Id uint_1 = b_.constant_uint(1), uint_2 = b_.constant_uint(2);
    const Id shift = b_.select(uint_[1], is_32_bit, uint_2, uint_1);
    const Id offset = b_.op(OpShiftLeftLogical, uint_[1], {index, shift});
    const Id start = load_member(system_constants_, {member});
    const Id address = b_.op(OpIAdd, uint_[1], {start, offset});
    const Id word = b_.op(OpShiftRightLogical, uint_[1], {address, uint_2});
    loaded = load_shared_memory(b_.op(OpBitcast, int_[1], {word}));
    // A 16 bit index is one half of the word.
    const Id uint_16 = b_.constant_uint(16), uint_3 = b_.constant_uint(3);
    const Id upper = b_.op(OpBitwiseAnd, uint_[1], {address, uint_2});
    const Id bits = b_.op(OpShiftLeftLogical, uint_[1], {upper, uint_3});
    const Id half = b_.op(OpBitFieldUExtract, uint_[1], {loaded, bits, uint_16});
    loaded = b_.select(uint_[1], is_32_bit, loaded, half);
    loaded = endian_swap(loaded, system(kSystemIndexEndian));
  }
  indexed.end();
  return indexed.phi(loaded, index);
}

void Translation::store_vertex_index(Id index) {
  const Id base = system(kSystemVertexBaseIndex);
  const Id lowest = system(kSystemVertexIndexMin), highest = system(kSystemVertexIndexMax);
  index = b_.op(OpIAdd, uint_[1], {index, b_.op(OpBitcast, uint_[1], {base})});
  index = b_.op(OpBitwiseAnd, uint_[1], {index, b_.constant_uint(kVertexIndexMask)});
  index = b_.glsl(kUClamp, uint_[1], {index, lowest, highest});
  const Id value = b_.op(OpConvertUToF, float_[1], {index});
  b_.store(value, b_.access_chain(kFunction, registers_, {int_0_, int_0_}));
}

void Translation::end_vertex() {
  const Id position_pointer = b_.access_chain(kOutput, per_vertex_, {b_.constant_int(kPosition)});
  const Id guest_position = b_.load(position_pointer);

  // The guest may give x, y and z divided by w already, and w or its reciprocal.
  Id w = b_.extract(guest_position, float_[1], 3);
  const Id w_is_w = flag(kFlagWNotReciprocal);
  const Id reciprocal = b_.exact(OpFDiv, float_[1], {one_[1], w});
  w = b_.select(float_[1], w_is_w, w, reciprocal);
  Id xy = b_.swizzle(float_[2], guest_position, {0, 1});
  const Id xy_divided = flag(kFlagXYDividedByW);
  const Id xy_by_w = b_.exact(OpVectorTimesScalar, float_[2], {xy, w});
  xy = b_.select(float_[2], b_.smear(xy_divided, bool_[2]), xy_by_w, xy);
  Id z = b_.extract(guest_position, float_[1], 2);
  const Id z_divided = flag(kFlagZDividedByW);
  const Id z_by_w = b_.exact(OpFMul, float_[1], {z, w});
  z = b_.select(float_[1], z_divided, z_by_w, z);
  Id xyz = b_.op(OpCompositeConstruct, float_[3], {xy, z});

  if (nan_clip_) {
    // A position that is not a number, enormous or all zero is a broken vertex (D256, D404). It is tested by its bits,
    // as a driver may take a test for NaN away, and its triangle is clipped by one distance far below zero.
    const Id xyzw = b_.op(OpCompositeConstruct, float_[4], {xyz, w});
    auto uint4 = [&](uint32_t bits) {
      const Id c = b_.constant_uint(bits);
      return b_.constant_composite(uint_[4], {c, c, c, c});
    };
    const Id largest = uint4(std::bit_cast<uint32_t>(config_.nan_clip_largest));
    const Id magnitude_mask = uint4(0x7FFFFFFF);
    const Id bits = b_.op(OpBitcast, uint_[4], {xyzw});
    const Id magnitude = b_.op(OpBitwiseAnd, uint_[4], {bits, magnitude_mask});
    const Id beyond = b_.op(OpAny, bool_[1], {b_.op(OpUGreaterThan, bool_[4], {magnitude, largest})});
    const Id all_zero = b_.op(OpAll, bool_[1], {b_.op(OpIEqual, bool_[4], {magnitude, uint4_0_})});
    const Id bad = b_.op(OpLogicalOr, bool_[1], {beyond, all_zero});
    xyz = b_.select(float_[3], b_.smear(bad, bool_[3]), zero_[3], xyz);
    w = b_.select(float_[1], bad, one_[1], w);
    const Id distance = b_.select(float_[1], bad, b_.constant_float(-kNanClipDistance), one_[1]);
    b_.store(distance, b_.access_chain(kOutput, per_vertex_, {b_.constant_int(kClipDistance), int_0_}));
  }

  xyz = b_.exact(OpFMul, float_[3], {xyz, system(kSystemNdcScale)});
  const Id offset = system(kSystemNdcOffset);
  xyz = b_.exact(OpFAdd, float_[3], {xyz, b_.exact(OpVectorTimesScalar, float_[3], {offset, w})});

  const uint32_t writes = program_.analysis.writes_point_size_edge_flag_kill_vertex;
  if (writes & kWritesVertexKill) {
    // A killed vertex takes its triangle with it: w is not a number then.
    const Id component = b_.constant_int(2);
    const Id kill = b_.load(b_.access_chain(kFunction, point_size_edge_flag_kill_vertex_, {component}));
    const Id killed = test_bits(b_.op(OpBitcast, uint_[1], {kill}), 0x7FFFFFFF);
    const Id nan = b_.op(OpBitcast, float_[1], {b_.constant_uint(0x7FC00000)});
    w = b_.select(float_[1], killed, nan, w);
  }

  auto load_point_size = [&] {
    return b_.load(b_.access_chain(kFunction, point_size_edge_flag_kill_vertex_, {int_0_}));
  };
  if (point_size_) b_.store(writes & kWritesPointSize ? load_point_size() : b_.constant_float(-1.0f), point_size_);

  if (host_type_ != kHostPointListAsTriangleStrip) {
    b_.store(b_.op(OpCompositeConstruct, float_[4], {xyz, w}), position_pointer);
    return;
  }

  // A point: each vertex of the strip goes to one corner of a square around it.
  const Id corner_bits[] = {b_.constant_uint(2), b_.constant_uint(1)};
  const Id uint2_0 = smear(uint_0_, uint_[2]);
  const Id corner_mask = b_.op(OpCompositeConstruct, uint_[2], corner_bits);
  const Id corner = b_.smear(b_.op(OpBitcast, uint_[1], {b_.load(vertex_index_)}), uint_[2]);
  const Id positive =
      b_.op(OpINotEqual, bool_[2], {b_.op(OpBitwiseAnd, uint_[2], {corner, corner_mask}), uint2_0});
  Id diameter = system(kSystemPointConstantDiameter);
  if (writes & kWritesPointSize) {
    const Id own = load_point_size();
    const Id own_2 = b_.smear(own, float_[2]);
    const Id has_own = b_.op(OpFOrdGreaterThanEqual, bool_[1], {own, zero_[1]});
    diameter = b_.select(float_[2], b_.smear(has_own, bool_[2]), own_2, diameter);
  }
  Id radius = b_.exact(OpFMul, float_[2], {diameter, system(kSystemPointScreenDiameterToNdcRadius)});
  radius = b_.exact(OpVectorTimesScalar, float_[2], {radius, w});
  const Id negative_radius = b_.exact(OpFNegate, float_[2], {radius});
  const Id step = b_.select(float_[2], positive, radius, negative_radius);
  xy = b_.exact(OpFAdd, float_[2], {b_.swizzle(float_[2], xyz, {0, 1}), step});
  z = b_.extract(xyz, float_[1], 2);
  b_.store(b_.op(OpCompositeConstruct, float_[4], {xy, z, w}), position_pointer);
  if (point_coordinates_) b_.store(b_.select(float_[2], positive, one_[2], zero_[2]), point_coordinates_);
}

// A rectangle list has three corners for each rectangle, and the fourth is made from them. So the program runs for
// all three in every host vertex: after a turn its results are kept, and the next turn starts from fresh variables.
void Translation::next_rectangle_vertex() {
  const Id corner = b_.load(rectangle_vertex_);
  const Id corner_int = b_.op(OpBitcast, int_[1], {corner});
  auto keep = [&](Id value, Id variable) { b_.store(value, b_.access_chain(kFunction, variable, {corner_int})); };
  keep(b_.load(b_.access_chain(kOutput, per_vertex_, {b_.constant_int(kPosition)})), rectangle_position_);
  if (nan_clip_) {
    const Id distance = b_.load(b_.access_chain(kOutput, per_vertex_, {b_.constant_int(kClipDistance), int_0_}));
    keep(distance, rectangle_clip_distance_);
  }
  for (uint32_t i = 0; i < kMaxInterpolators; ++i) {
    if (!interpolator_[i]) continue;
    const Id pointer = b_.access_chain(kFunction, rectangle_interpolator_[i], {corner_int});
    b_.store(b_.load(interpolator_[i]), pointer);
  }

  const Id last = b_.op(OpIEqual, bool_[1], {corner, b_.constant_uint(2)});
  If more(b_, not_(last), kSelectionDontFlatten);
  {
    const Id next = b_.op(OpIAdd, uint_[1], {corner, b_.constant_uint(1)});
    b_.store(next, rectangle_vertex_);
    b_.store(b_.constant_bool(false), predicate_);
    b_.store(uint4_0_, loop_count_);
    b_.store(int_0_, address_register_);
    b_.store(int4_0_, loop_address_);
    b_.store(zero_[1], previous_scalar_);
    b_.store(int_0_, vertex_fetch_address_);
    b_.store(zero_[1], fetch_lod_);
    b_.store(zero_[3], fetch_gradients_h_);
    b_.store(zero_[3], fetch_gradients_v_);
    for (uint32_t i = 0; i < register_count_; ++i) {
      b_.store(zero_[4], b_.access_chain(kFunction, registers_, {b_.constant_int(int32_t(i))}));
    }
    for (uint32_t i = 0; i < kMaxInterpolators; ++i) {
      if (interpolator_[i]) b_.store(zero_[4], interpolator_[i]);
    }
    if (point_size_edge_flag_kill_vertex_) {
      const Id none = b_.constant_composite(float_[3], {b_.constant_float(-1.0f), zero_[1], zero_[1]});
      b_.store(none, point_size_edge_flag_kill_vertex_);
    }
    if (register_count_) {
      const Id strip_index = b_.op(OpBitcast, uint_[1], {b_.load(vertex_index_)});
      const Id primitive = b_.op(OpShiftRightLogical, uint_[1], {strip_index, b_.constant_uint(2)});
      const Id first = b_.op(OpIMul, uint_[1], {primitive, b_.constant_uint(3)});
      store_vertex_index(load_strip_vertex_index(b_.op(OpIAdd, uint_[1], {first, next})));
    }
    if (switch_header_) next_place_operands_.insert(next_place_operands_.end(), {int_0_, b_.block().label});
    b_.branch(*loop_continue_);
  }
  more.begin_else(false);
  write_rectangle_corner();
  more.end();
}

// After the third turn: this host vertex is one of the guest's corners in the order of the strip, or the fourth one.
void Translation::write_rectangle_corner() {
  const Id uint_3 = b_.constant_uint(3);
  const Id index = b_.op(OpBitcast, uint_[1], {b_.load(vertex_index_)});
  const Id host_corner = b_.op(OpBitwiseAnd, uint_[1], {index, uint_3});
  const Id is_fourth = b_.op(OpIEqual, bool_[1], {host_corner, uint_3});
  const Id is_0 = b_.op(OpIEqual, bool_[1], {host_corner, uint_0_});
  const Id is_1 = b_.op(OpIEqual, bool_[1], {host_corner, b_.constant_uint(1)});
  const Id ints[] = {int_0_, b_.constant_int(1), b_.constant_int(2), b_.constant_int(3)};

  // The corner across from the longest edge comes first, so the diagonal is between the other two.
  Id length[3];
  for (uint32_t i = 0; i < 3; ++i) {
    const Id from = ints[(1 + i) % 3], to = ints[(2 + i) % 3];
    auto edge = [&](uint32_t axis) {
      auto load = [&](Id corner) {
        return b_.load(b_.access_chain(kFunction, rectangle_position_, {corner, ints[axis]}));
      };
      const Id start = load(from), end = load(to);
      return b_.op(OpFSub, float_[1], {end, start});
    };
    const Id x = edge(0), y = edge(1);
    const Id y_squared = b_.op(OpFMul, float_[1], {y, y}), x_squared = b_.op(OpFMul, float_[1], {x, x});
    length[i] = b_.op(OpFAdd, float_[1], {x_squared, y_squared});
  }
  auto longer = [&](uint32_t a, uint32_t b) {
    return b_.op(OpFOrdGreaterThan, bool_[1], {length[a], length[b]});
  };
  Id corners[3];
  corners[0] = b_.select(int_[1], longer(1, 2), ints[1], ints[2]);
  const Id longest_is_0_of_2 = longer(0, 2), longest_is_0_of_1 = longer(0, 1);
  const Id longest_is_0 = b_.op(OpLogicalAnd, bool_[1], {longest_is_0_of_1, longest_is_0_of_2});
  corners[0] = b_.select(int_[1], longest_is_0, ints[0], corners[0]);
  for (uint32_t i = 1; i < 3; ++i) {
    const Id next = b_.op(OpIAdd, int_[1], {corners[0], ints[i]});
    const Id wrapped = b_.op(OpISub, int_[1], {next, ints[3]});
    corners[i] = b_.select(int_[1], b_.op(OpSLessThan, bool_[1], {next, ints[3]}), next, wrapped);
  }

  auto corner_value = [&](Id variable, Id type) {
    Id values[3];
    for (uint32_t i = 0; i < 3; ++i) values[i] = b_.load(b_.access_chain(kFunction, variable, {corners[i]}));
    const Id of_1_or_2 = b_.select(type, is_1, values[1], values[2]);
    const Id own = b_.select(type, is_0, values[0], of_1_or_2);
    const Id fourth = b_.exact(OpFAdd, type, {b_.exact(OpFSub, type, {values[1], values[0]}), values[2]});
    return std::pair(fourth, own);
  };
  for (uint32_t i = 0; i < kMaxInterpolators; ++i) {
    if (!interpolator_[i]) continue;
    const auto [fourth, own] = corner_value(rectangle_interpolator_[i], float_[4]);
    b_.store(b_.select(float_[4], is_fourth, fourth, own), interpolator_[i]);
  }
  const Id position_pointer = b_.access_chain(kOutput, per_vertex_, {b_.constant_int(kPosition)});
  const auto [position, own_position] = corner_value(rectangle_position_, float_[4]);
  b_.store(b_.select(float_[4], is_fourth, position, own_position), position_pointer);
  if (nan_clip_) {
    const auto [distance, own_distance] = corner_value(rectangle_clip_distance_, float_[1]);
    const Id pointer = b_.access_chain(kOutput, per_vertex_, {b_.constant_int(kClipDistance), int_0_});
    b_.store(b_.select(float_[1], is_fourth, distance, own_distance), pointer);
  }
}

}  // namespace bf_shaders::translate
