// The Xbox 360 GPU's shader microcode: see microcode.h.

#include "microcode.h"

namespace bf_shaders::translate {

// Control flow.

When FlowInstruction::when() const {
  switch (op()) {
    case Flow::kCondExec:
    case Flow::kCondExecEnd:
    case Flow::kCondExecPredClean:
    case Flow::kCondExecPredCleanEnd:
      return When::kBoolConstant;
    case Flow::kCondExecPred:
    case Flow::kCondExecPredEnd:
      return When::kPredicate;
    case Flow::kCondCall:
    case Flow::kCondJmp:
      return Bits(word0, 13, 1) ? When::kAlways : Bits(word0, 14, 1) ? When::kPredicate : When::kBoolConstant;
    default:
      return When::kAlways;
  }
}

std::vector<FlowInstruction> UnpackFlow(const uint32_t* words, uint32_t pairs) {
  std::vector<FlowInstruction> flow(size_t(pairs) * 2);
  for (uint32_t i = 0; i < pairs; ++i, words += 3) {
    flow[i * 2] = {words[0], words[1] & 0xFFFF};
    flow[i * 2 + 1] = {words[1] >> 16 | words[2] << 16, words[2] >> 16};
  }
  return flow;
}

// Operands and results.

uint32_t Operand::same_components(const Operand& other) const {
  if (source != other.source || index != other.index || address != other.address || negated != other.negated ||
      absolute != other.absolute) {
    return 0;
  }
  uint32_t same = 0;
  for (uint32_t i = 0; i < 4; ++i) same |= uint32_t(component(i) == other.component(i)) << i;
  return same;
}

uint32_t Result::used_result_components() const {
  const uint32_t mask = used_write_mask();
  uint32_t used = 0;
  for (uint32_t i = 0; i < 4; ++i) {
    if (mask >> i & 1 && components[i] <= kW) used |= 1u << components[i];
  }
  return used;
}

uint32_t Result::used_constant_components(uint32_t& ones) const {
  const uint32_t mask = used_write_mask();
  uint32_t constant = 0;
  ones = 0;
  for (uint32_t i = 0; i < 4; ++i) {
    if (!(mask >> i & 1) || components[i] <= kW) continue;
    constant |= 1u << i;
    if (components[i] == kOne) ones |= 1u << i;
  }
  return constant;
}

// Fetches.

uint32_t VertexFormatWords(VertexFormat format, uint32_t used) {
  if (!used) return 0;
  const uint32_t low_pair = used & 0b0011 ? 1 : 0, high_pair = used & 0b1100 ? 2 : 0;
  switch (format) {
    case VertexFormat::k_8_8_8_8:
    case VertexFormat::k_2_10_10_10: return 1;
    case VertexFormat::k_10_11_11:
    case VertexFormat::k_11_11_10: return used & 0b0111 ? 1 : 0;
    case VertexFormat::k_16_16:
    case VertexFormat::k_16_16_FLOAT: return low_pair;
    case VertexFormat::k_16_16_16_16:
    case VertexFormat::k_16_16_16_16_FLOAT: return low_pair | high_pair;
    case VertexFormat::k_32:
    case VertexFormat::k_32_FLOAT: return used & 0b0001;
    case VertexFormat::k_32_32:
    case VertexFormat::k_32_32_FLOAT: return used & 0b0011;
    case VertexFormat::k_32_32_32_FLOAT: return used & 0b0111;
    case VertexFormat::k_32_32_32_32:
    case VertexFormat::k_32_32_32_32_FLOAT: return used;
  }
  return 0;
}

uint32_t VertexFormatComponents(VertexFormat format) {
  switch (format) {
    case VertexFormat::k_32:
    case VertexFormat::k_32_FLOAT: return 1;
    case VertexFormat::k_16_16:
    case VertexFormat::k_16_16_FLOAT:
    case VertexFormat::k_32_32:
    case VertexFormat::k_32_32_FLOAT: return 2;
    case VertexFormat::k_10_11_11:
    case VertexFormat::k_11_11_10:
    case VertexFormat::k_32_32_32_FLOAT: return 3;
    case VertexFormat::k_8_8_8_8:
    case VertexFormat::k_2_10_10_10:
    case VertexFormat::k_16_16_16_16:
    case VertexFormat::k_16_16_16_16_FLOAT:
    case VertexFormat::k_32_32_32_32:
    case VertexFormat::k_32_32_32_32_FLOAT: return 4;
  }
  return 0;
}

namespace {

// The register a fetch writes: word 0 has the register, word 1 3 bits per component.
Result FetchResult(const uint32_t* words) {
  Result result;
  result.target = Target::kRegister;
  result.index = Bits(words[0], 12, 6);
  result.address = Bits(words[0], 18, 1) ? Address::kLoop : Address::kAbsolute;
  result.written = 0b1111;
  for (uint32_t i = 0; i < 4; ++i) {
    const uint32_t from = Bits(words[1], i * 3, 3);
    result.components[i] = from <= kOne ? Component(from) : kZero;
    if (from == 7) result.written &= ~(1u << i);  // the register keeps its component
  }
  return result;
}

Operand FetchSource(uint32_t word0) {
  Operand operand;
  operand.index = Bits(word0, 5, 6);
  operand.address = Bits(word0, 11, 1) ? Address::kLoop : Address::kAbsolute;
  return operand;
}

}  // namespace

VertexFetchInstruction ParseVertexFetch(const uint32_t* words, uint32_t previous_full[3]) {
  VertexFetchInstruction fetch;
  fetch.mini = Bits(words[1], 30, 1) != 0;
  fetch.predicated = Bits(words[1], 31, 1) != 0;
  fetch.condition = Bits(words[2], 31, 1) != 0;
  fetch.result = FetchResult(words);

  const uint32_t* full = fetch.mini ? previous_full : words;
  fetch.index = FetchSource(full[0]);
  fetch.index.count = 1;
  fetch.index.components[0] = Component(Bits(full[0], 30, 2));
  fetch.fetch_constant = Bits(full[0], 20, 5) * 3 + Bits(full[0], 25, 2);
  fetch.own_fetch_constant = Bits(words[0], 20, 5) * 3 + Bits(words[0], 25, 2);
  fetch.stride = Bits(full[2], 0, 8);
  fetch.index_rounded = Bits(full[1], 15, 1) != 0;

  fetch.format = VertexFormat(Bits(words[1], 16, 6));
  fetch.offset = SignedBits(words[2], 8, 23);
  fetch.exp_adjust = SignedBits(words[1], 24, 6);
  fetch.is_signed = Bits(words[1], 12, 1) != 0;
  fetch.is_integer = Bits(words[1], 13, 1) != 0;
  fetch.signed_zero_repeats = Bits(words[1], 14, 1) != 0;
  if (!fetch.mini) {
    for (int i = 0; i < 3; ++i) previous_full[i] = words[i];
  }
  return fetch;
}

TextureFetchInstruction ParseTextureFetch(const uint32_t* words) {
  TextureFetchInstruction fetch;
  fetch.op = FetchOf(words);
  fetch.dimension = Dimension(Bits(words[2], 14, 2));
  fetch.predicated = Bits(words[1], 31, 1) != 0;
  fetch.condition = Bits(words[2], 31, 1) != 0;

  const bool sets = fetch.op == Fetch::kSetLod || fetch.op == Fetch::kSetGradientsHorizontal ||
                    fetch.op == Fetch::kSetGradientsVertical;
  if (!sets) fetch.result = FetchResult(words);

  fetch.coordinates = FetchSource(words[0]);
  switch (fetch.op) {
    case Fetch::kGetGradients: fetch.coordinates.count = 2; break;
    case Fetch::kSetLod: fetch.coordinates.count = 1; break;
    case Fetch::kSetGradientsHorizontal:
    case Fetch::kSetGradientsVertical: fetch.coordinates.count = 3; break;
    default:
      fetch.coordinates.count = fetch.dimension == Dimension::k1D ? 1 : fetch.dimension == Dimension::k2D ? 2 : 3;
      break;
  }
  // The third one is kept too: a 2D fetch of the soft shadow reads the receiver's depth there.
  for (uint32_t i = 0; i < 3; ++i) fetch.coordinates.components[i] = Component(Bits(words[0], 26 + i * 2, 2));
  if (sets) return fetch;

  fetch.has_fetch_constant = true;
  fetch.fetch_constant = Bits(words[0], 20, 5);
  fetch.fetch_valid_only = Bits(words[0], 19, 1) != 0;
  fetch.unnormalized = Bits(words[0], 25, 1) != 0;
  fetch.mag = Filter(Bits(words[1], 12, 2));
  fetch.min = Filter(Bits(words[1], 14, 2));
  fetch.mip = Filter(Bits(words[1], 16, 2));
  fetch.aniso = Bits(words[1], 18, 3);
  fetch.vol_mag = Filter(Bits(words[1], 24, 2));
  fetch.vol_min = Filter(Bits(words[1], 26, 2));
  fetch.use_computed_lod = Bits(words[1], 28, 1) != 0;
  fetch.use_register_lod = Bits(words[1], 29, 1) != 0;
  fetch.use_register_gradients = Bits(words[2], 0, 1) != 0;
  fetch.lod_bias = float(SignedBits(words[2], 2, 7)) * (1.0f / 16.0f);
  fetch.offset_x = float(SignedBits(words[2], 16, 5)) * 0.5f;
  fetch.offset_y = float(SignedBits(words[2], 21, 5)) * 0.5f;
  fetch.offset_z = float(SignedBits(words[2], 26, 5)) * 0.5f;
  return fetch;
}

uint32_t TextureFetchInstruction::non_zero_components() const {
  uint32_t components = 0;
  switch (op) {
    case Fetch::kTextureFetch:
    case Fetch::kGetGradients: components = 0b1111; break;
    case Fetch::kGetBorderColorFraction:
    case Fetch::kGetComputedLod: components = 0b0001; break;
    case Fetch::kGetWeights:
      components = dimension == Dimension::k1D ? 0b1001 : dimension == Dimension::k3DOrStacked ? 0b1111 : 0b1011;
      if (mip == Filter::kBaseMap || mip == Filter::kPoint) components &= 0b0111;
      break;
    default: break;
  }
  return result.used_result_components() & components;
}

// ALU.

namespace {

// How many operands a vector operation has, and the components it can read of each.
struct VectorTraits {
  uint8_t count;
  uint8_t components[3];
};

VectorTraits TraitsOf(Vector op) {
  switch (op) {
    case Vector::kFrc:
    case Vector::kTrunc:
    case Vector::kFloor:
    case Vector::kMax4: return {1, {0b1111, 0, 0}};
    case Vector::kMad:
    case Vector::kCndEq:
    case Vector::kCndGe:
    case Vector::kCndGt: return {3, {0b1111, 0b1111, 0b1111}};
    case Vector::kDp3: return {2, {0b0111, 0b0111, 0}};
    case Vector::kDp2Add: return {3, {0b0011, 0b0011, 0b0001}};
    case Vector::kSetpEqPush:
    case Vector::kSetpNePush:
    case Vector::kSetpGtPush:
    case Vector::kSetpGePush: return {2, {0b1001, 0b1001, 0}};
    case Vector::kDst: return {2, {0b0110, 0b1010, 0}};
    default: return uint32_t(op) <= uint32_t(Vector::kMaxA) ? VectorTraits{2, {0b1111, 0b1111, 0}} : VectorTraits{};
  }
}

uint32_t ScalarOperandCount(Scalar op) {
  if (op == Scalar::kSetpClr || op >= Scalar::kRetainPrev || uint32_t(op) == 41) return 0;
  return op >= Scalar::kMulsc0 && op <= Scalar::kSubsc1 ? 2 : 1;
}

// The one operand of these is two components, a in w and b in x.
bool ScalarOperandIsPair(Scalar op) {
  switch (op) {
    case Scalar::kAdds:
    case Scalar::kMuls:
    case Scalar::kMulsPrev2:
    case Scalar::kMaxs:
    case Scalar::kMins:
    case Scalar::kMaxAs:
    case Scalar::kMaxAsf:
    case Scalar::kSubs: return true;
    default: return false;
  }
}

// A component number is kept as the distance from its own place.
Component Swizzled(uint32_t swizzle, uint32_t i) { return Component((Bits(swizzle, i * 2, 2) + i) & 3); }

// The words of an ALU instruction by source number, 1 to 3.
struct AluWords {
  const uint32_t* w;

  uint32_t reg(uint32_t i) const { return Bits(w[2], 24 - i * 8, 8); }
  bool is_register(uint32_t i) const { return Bits(w[2], 32 - i, 1) != 0; }
  uint32_t swizzle(uint32_t i) const { return Bits(w[1], 24 - i * 8, 8); }
  bool negated(uint32_t i) const { return Bits(w[1], 27 - i, 1) != 0; }
  bool absolute_constants() const { return Bits(w[0], 7, 1) != 0; }
  // The two constants an instruction can read each have a bit for an index added to their number. Which source is
  // the first constant depends on the sources before it.
  Address constant_address(uint32_t i) const {
    bool second = false;
    for (uint32_t before = 1; before < i; ++before) second |= !is_register(before);
    if (!Bits(w[1], second ? 30 : 31, 1)) return Address::kAbsolute;
    return Bits(w[1], 29, 1) ? Address::kAddressRegister : Address::kLoop;
  }
  Operand constant(uint32_t i) const {
    Operand operand;
    operand.source = Source::kFloatConstant;
    operand.index = reg(i);
    operand.address = constant_address(i);
    operand.negated = negated(i);
    operand.absolute = absolute_constants();
    return operand;
  }
  Operand source(uint32_t i, uint32_t count) const {
    Operand operand;
    if (is_register(i)) {
      operand.index = reg(i) & 0x3F;
      operand.address = reg(i) & 0x40 ? Address::kLoop : Address::kAbsolute;
      operand.negated = negated(i);
      operand.absolute = (reg(i) & 0x80) != 0;
    } else {
      operand = constant(i);
    }
    operand.count = count;
    if (count == 4) {
      for (uint32_t c = 0; c < 4; ++c) operand.components[c] = Swizzled(swizzle(i), c);
    } else {
      operand.components[0] = Swizzled(swizzle(i), 3);
      if (count == 2) operand.components[1] = Swizzled(swizzle(i), 0);
    }
    return operand;
  }
};

// Where an export goes, by the register number in the instruction.
void ExportTarget(uint32_t reg, bool vertex_shader, Target& target, uint32_t& index) {
  target = Target::kNone;
  index = 0;
  if (reg == 32) {
    target = Target::kExportAddress;
  } else if (reg >= 33 && reg <= 37) {
    target = Target::kExportData;
    index = reg - 33;
  } else if (vertex_shader) {
    if (reg < 16) {
      target = Target::kInterpolator;
      index = reg;
    } else if (reg == 62) {
      target = Target::kPosition;
    } else if (reg == 63) {
      target = Target::kPointSizeEdgeFlagKillVertex;
    }
  } else if (reg < 4) {
    target = Target::kColor;
    index = reg;
  } else if (reg == 61) {
    target = Target::kDepth;
  }
}

}  // namespace

uint32_t AluInstruction::needed_components(uint32_t i, uint32_t used) const {
  uint32_t components = used;
  switch (vector) {
    case Vector::kDp4:
    case Vector::kMax4:
    case Vector::kCube: components = used ? 0b1111 : 0; break;
    case Vector::kDp3: components = used ? 0b0111 : 0; break;
    case Vector::kDp2Add: components = !used ? 0 : i == 3 ? 0b0001 : 0b0011; break;
    case Vector::kSetpEqPush:
    case Vector::kSetpNePush:
    case Vector::kSetpGtPush:
    case Vector::kSetpGePush: components = used ? 0b1001 : 0b1000; break;
    case Vector::kKillEq:
    case Vector::kKillGt:
    case Vector::kKillGe:
    case Vector::kKillNe: components = 0b1111; break;
    case Vector::kMaxA:
      if (i == 1) components |= 0b1000;  // w is the new address register
      break;
    default: break;
  }
  return components & TraitsOf(vector).components[i - 1];
}

AluInstruction ParseAlu(const uint32_t* words, bool vertex_shader) {
  const AluWords w{words};
  AluInstruction alu;
  alu.predicated = Bits(words[1], 28, 1) != 0;
  alu.condition = Bits(words[1], 27, 1) != 0;

  const bool exports = Bits(words[0], 15, 1) != 0;
  Target target = Target::kRegister;
  uint32_t export_index = 0;
  if (exports) ExportTarget(Bits(words[0], 0, 6), vertex_shader, target, export_index);
  auto result = [&](uint32_t reg_at, uint32_t clamp_at, uint32_t written) {
    Result r;
    r.target = target;
    r.index = exports ? export_index : Bits(words[0], reg_at, 6);
    if (!exports && Bits(words[0], reg_at + 6, 1)) r.address = Address::kLoop;
    r.clamped = Bits(words[0], clamp_at, 1) != 0;
    r.written = written;
    return r;
  };

  // An export has no register for its scalar result, so the two write masks together say more: a component in both
  // is 1, and one in neither is 0 when the scalar's index bit is set.
  const uint32_t vector_mask = Bits(words[0], 16, 4), scalar_mask = Bits(words[0], 20, 4);
  uint32_t zeros = 0, ones = 0;
  if (exports) {
    ones = vector_mask & scalar_mask;
    if (Bits(words[0], 14, 1)) zeros = ~(vector_mask | scalar_mask) & 0b1111;
  }
  alu.vector = Vector(Bits(words[2], 24, 5));
  alu.vector_result = result(0, 24, exports ? (vector_mask & ~scalar_mask) | zeros | ones : vector_mask);
  for (uint32_t i = 0; i < 4; ++i) {
    if (zeros >> i & 1) alu.vector_result.components[i] = kZero;
    if (ones >> i & 1) alu.vector_result.components[i] = kOne;
  }
  alu.vector_operand_count = TraitsOf(alu.vector).count;
  for (uint32_t i = 0; i < alu.vector_operand_count; ++i) alu.vector_operands[i] = w.source(i + 1, 4);

  alu.scalar = Scalar(Bits(words[0], 26, 6));
  alu.scalar_result = result(8, 25, exports ? scalar_mask & ~vector_mask : scalar_mask);
  alu.scalar_operand_count = ScalarOperandCount(alu.scalar);
  if (alu.scalar_operand_count == 1) {
    alu.scalar_operands[0] = w.source(3, ScalarOperandIsPair(alu.scalar) ? 2 : 1);
  } else if (alu.scalar_operand_count == 2) {
    // A constant's w and a register's x. The register's number is in bits that mean something else elsewhere.
    Operand& constant = alu.scalar_operands[0];
    constant = w.constant(3);
    constant.count = 1;
    constant.components[0] = Swizzled(w.swizzle(3), 3);
    Operand& reg = alu.scalar_operands[1];
    reg.index = (uint32_t(alu.scalar) & 1) | Bits(words[2], 29, 1) << 1 | (w.swizzle(3) & 0x3C);
    reg.negated = constant.negated;
    reg.absolute = constant.absolute;
    reg.count = 1;
    reg.components[0] = Swizzled(w.swizzle(3), 0);
  }
  return alu;
}

}  // namespace bf_shaders::translate
