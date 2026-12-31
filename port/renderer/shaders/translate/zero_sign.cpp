// Where a program can tell +0 from -0: see zero_sign.h.

#include "zero_sign.h"

#include <algorithm>
#include <array>

#include "microcode.h"

namespace bf_shaders::translate {

namespace {

// Of the position 1 / w is made (vertex.cpp), and its other parts only go to the rasterizer. A color and a depth can lie
// in a target that keeps the sign, for another shader to read. An interpolated zero that a pixel shader can tell is made
// +0 there (pixel.cpp).
bool export_tells(Target target, uint32_t component) {
  switch (target) {
    case Target::kPosition: return component == kW;
    case Target::kInterpolator: return false;
    default: return true;
  }
}

}  // namespace

ZeroSigns::ZeroSigns(const Program& program)
    : told_(program.words.size() / 3, 0), inputs_(kRegisters, 0) {
  const std::vector<FlowInstruction> flow = UnpackFlow(program.words.data(), program.flow_pairs);
  const uint32_t count = uint32_t(flow.size());
  // What the translator does not follow either (translation.cpp).
  for (const FlowInstruction& f : flow) {
    if (f.op() != Flow::kCondCall && f.op() != Flow::kReturn) continue;
    std::fill(told_.begin(), told_.end(), uint8_t(0xFF));
    std::fill(inputs_.begin(), inputs_.end(), uint8_t(0xF));
    return;
  }

  std::vector<State> before(count + 1);  // the last one is the program's end, where nothing tells
  bool changed = true;
  while (changed) {
    changed = false;
    for (uint32_t i = count; i-- > 0;) {
      const FlowInstruction& f = flow[i];
      const bool ends = f.is_exec() && f.exec_ends_program() && f.when() == When::kAlways;
      State state = ends ? State{} : before[i + 1];
      if (f.op() == Flow::kLoopStart || f.op() == Flow::kLoopEnd || f.op() == Flow::kCondJmp) {
        const State& there = before[std::min(f.target(), count)];
        for (uint32_t r = 0; r < kRegisters; ++r) state.registers[r] |= there.registers[r];
        state.previous |= there.previous;
      } else if (f.is_exec()) {
        std::array<Instruction, 8> list;
        uint32_t sequence = f.exec_sequence(), n = 0;
        for (uint32_t k = 0; k < f.exec_count(); ++k, sequence >>= 2) {
          list[n++] = {f.exec_address() + k, (sequence & 1) != 0, f.when() != When::kAlways};
        }
        while (n) go_back(list[--n], program, state);
      }
      if (state == before[i]) continue;
      before[i] = state;
      changed = true;
    }
  }
  std::copy(std::begin(before[0].registers), std::end(before[0].registers), inputs_.begin());
}

void ZeroSigns::go_back(const Instruction& i, const Program& program, State& state) {
  i.fetch ? fetch(i, program, state) : alu(i, program, state);
}

// The register's written components no longer hold what they held before this instruction.
#define BF_FORGET(result, conditional)                                                                   \
  if (!(conditional) && (result).target == Target::kRegister && (result).address == Address::kAbsolute) \
    state.registers[(result).index % kRegisters] &= uint8_t(~(result).used_write_mask());

void ZeroSigns::fetch(const Instruction& i, const Program& program, State& state) {
  const uint32_t* words = program.words.data() + size_t(i.place) * 3;
  const bool of_vertices = FetchOf(words) == Fetch::kVertexFetch;
  uint32_t full[3] = {};
  const TextureFetchInstruction texture = of_vertices ? TextureFetchInstruction{} : ParseTextureFetch(words);
  const VertexFetchInstruction vertex = of_vertices ? ParseVertexFetch(words, full) : VertexFetchInstruction{};
  const Result& result = of_vertices ? vertex.result : texture.result;
  const uint32_t written = result.used_write_mask();
  bool told = false;
  for (uint32_t r = 0; r < kRegisters; ++r) {
    if (result.target != Target::kRegister || (result.address == Address::kAbsolute && r != result.index)) continue;
    told |= (state.registers[r] & written) != 0;
  }
  BF_FORGET(result, i.conditional || (of_vertices ? vertex.predicated : texture.predicated));
  // A place in memory or in a picture is the same for both zeros. A gradient or a weight made of a coordinate may be a
  // zero with its sign.
  if (!of_vertices && told && texture.op != Fetch::kTextureFetch) {
    for (uint32_t c = 0; c < 3; ++c) state.registers[texture.coordinates.index % kRegisters] |= uint8_t(1u << texture.coordinates.component(c));
  }
}

void ZeroSigns::alu(const Instruction& i, const Program& program, State& state) {
  const AluInstruction alu = ParseAlu(program.words.data() + size_t(i.place) * 3, program.vertex);
  if (alu.is_nop()) return;
  const bool conditional = i.conditional || alu.predicated;

  // The components of an operation's result whose zero is told apart by something behind this instruction.
  auto told_of = [&](const Result& r) {
    const uint32_t written = r.used_write_mask();
    uint32_t told = 0;
    for (uint32_t c = 0; c < 4; ++c) {
      if (!(written >> c & 1) || r.components[c] > kW) continue;
      bool tells = false;
      if (r.target != Target::kRegister) {
        tells = export_tells(r.target, c);
      } else if (r.address == Address::kAbsolute) {
        tells = state.registers[r.index % kRegisters] >> c & 1;
      } else {
        for (const uint8_t bits : state.registers) tells |= bits >> c & 1;
      }
      if (tells) told |= 1u << r.components[c];
    }
    return told;
  };
  const uint32_t vector = told_of(alu.vector_result);
  bool scalar = told_of(alu.scalar_result) != 0;
  const bool keeps_previous = alu.scalar == Scalar::kRetainPrev || uint32_t(alu.scalar) > uint32_t(Scalar::kRetainPrev);
  if (!keeps_previous) {
    scalar |= state.previous;
    if (!conditional) state.previous = false;
  } else if (scalar) {
    state.previous = true;
  }
  told_[i.place] |= uint8_t(vector | (scalar ? kScalar : 0));

  BF_FORGET(alu.vector_result, conditional);
  BF_FORGET(alu.scalar_result, conditional);

  // The components of an operand whose own zero's sign goes on into the result.
  auto from = [&](const Operand& o, uint32_t components) {
    if (o.source != Source::kRegister || o.absolute) return;
    for (uint32_t c = 0; c < 4; ++c) {
      if (!(components >> c & 1)) continue;
      const uint8_t bit = uint8_t(1u << o.component(c));
      if (o.address == Address::kAbsolute) {
        state.registers[o.index % kRegisters] |= bit;
      } else {
        for (uint8_t& r : state.registers) r |= bit;
      }
    }
  };
  // A product's zero has the sign that the rule or this card gives it, whatever its factors' zeros had. A sum of
  // products has it only where all of them are 0, and then it is theirs.
  if (vector) {
    const Operand* const v = alu.vector_operands;
    switch (alu.vector) {
      case Vector::kAdd:
      case Vector::kMax:
      case Vector::kMin:
      case Vector::kMaxA: from(v[0], vector), from(v[1], vector); break;
      case Vector::kFrc:
      case Vector::kTrunc:
      case Vector::kFloor: from(v[0], vector); break;
      case Vector::kMad: from(v[2], vector); break;
      case Vector::kCndEq:
      case Vector::kCndGe:
      case Vector::kCndGt: from(v[1], vector), from(v[2], vector); break;
      case Vector::kDp2Add: from(v[2], 0b0001); break;
      case Vector::kCube:
      case Vector::kMax4: from(v[0], 0b1111); break;
      case Vector::kDst:
        if (vector & 0b0100) from(v[0], 0b0100);
        if (vector & 0b1000) from(v[1], 0b1000);
        break;
      default: break;  // a product, 0 or 1, or a counter
    }
  }
  const Operand* const s = alu.scalar_operands;
  switch (alu.scalar) {
    // These tell the zeros apart, whoever wants the result.
    case Scalar::kRcpc:
    case Scalar::kRcpf:
    case Scalar::kRcp:
    case Scalar::kRsqc:
    case Scalar::kRsqf:
    case Scalar::kRsq: from(s[0], 0b0001); break;
    case Scalar::kAdds:
    case Scalar::kSubs:
    case Scalar::kMaxs:
    case Scalar::kMins:
    case Scalar::kMaxAs:
    case Scalar::kMaxAsf:
      if (scalar) from(s[0], 0b0011);
      break;
    case Scalar::kAddsPrev:
    case Scalar::kSubsPrev:
      if (scalar) from(s[0], 0b0001), state.previous = true;
      break;
    case Scalar::kFrcs:
    case Scalar::kTruncs:
    case Scalar::kFloors:
    case Scalar::kSqrt:
    case Scalar::kSin:
      if (scalar) from(s[0], 0b0001);
      break;
    case Scalar::kAddsc0:
    case Scalar::kAddsc1:
    case Scalar::kSubsc0:
    case Scalar::kSubsc1:
      if (scalar) from(s[1], 0b0001);
      break;
    default: break;  // products, comparisons, a power of 2, a logarithm and a cosine are the same for both zeros
  }
}
#undef BF_FORGET

}  // namespace bf_shaders::translate
