// Which numbers of a program are certainly finite: see finite.h.

#include "finite.h"

#include <algorithm>

#include "../matched.h"

namespace bf_shaders::translate {

FiniteNumbers::State::State() { std::fill(&registers[0][0], &registers[0][0] + 4 * kRegisters, kAny); }

// Of a result: what can be above the largest float may be infinite. The larger of two sizes is kAny when one is.
FiniteNumbers::Size FiniteNumbers::held(int size) { return size > 127 ? kAny : Size(size); }

FiniteNumbers::Size FiniteNumbers::product(Size a, Size b) { return a == kAny || b == kAny ? kAny : held(a + b); }

FiniteNumbers::Size FiniteNumbers::sum(Size a, Size b) { return held(std::max(a, b) + 1); }

FiniteNumbers::FiniteNumbers(const Program& program) : places_(program.words.size() / 3) {
  const std::vector<FlowInstruction> flow = UnpackFlow(program.words.data(), program.flow_pairs);
  const uint32_t count = uint32_t(flow.size());
  // A subroutine comes back to more places than one. No program of the game has one.
  for (const FlowInstruction& f : flow) {
    if (f.op() == Flow::kCondCall || f.op() == Flow::kReturn) return;
  }
  std::vector<State> before(count + 1);
  before[0].reached = true;
  bool changed = true;
  for (uint32_t round = 0; changed; ++round) {
    changed = false;
    // What is known of a number only becomes less. In a loop its size may grow without an end.
    const auto join = [&](uint32_t at, const State& from) {
      State& to = before[std::min(at, count)];
      if (!to.reached) {
        to = from;
        changed = true;
        return;
      }
      const auto add = [&](Size& a, Size b) {
        if (b <= a) return;
        a = round > 8 ? kAny : b;
        changed = true;
      };
      for (uint32_t r = 0; r < kRegisters; ++r) {
        for (uint32_t c = 0; c < 4; ++c) add(to.registers[r][c], from.registers[r][c]);
      }
      add(to.previous, from.previous);
    };
    for (uint32_t i = 0; i < count; ++i) {
      if (!before[i].reached) continue;
      const FlowInstruction& f = flow[i];
      State state = before[i];
      if (f.op() == Flow::kLoopStart || f.op() == Flow::kLoopEnd || f.op() == Flow::kCondJmp) join(f.target(), state);
      if (f.is_exec()) {
        uint32_t sequence = f.exec_sequence();
        const bool conditional = f.when() != When::kAlways;
        for (uint32_t k = 0; k < f.exec_count(); ++k, sequence >>= 2) {
          const uint32_t place = f.exec_address() + k;
          sequence & 1 ? fetch(place, program, conditional, state) : alu(place, program, conditional, state);
        }
        if (f.exec_ends_program() && !conditional) continue;
      }
      join(i + 1, state);
    }
  }
}

void FiniteNumbers::store(State& state, bool conditional, Address address, uint32_t index, uint32_t component,
                          Size value) {
  if (address == Address::kAbsolute) {
    Size& to = state.registers[index % kRegisters][component];
    to = conditional ? std::max(to, value) : value;
    return;
  }
  for (auto& r : state.registers) r[component] = std::max(r[component], value);
}

void FiniteNumbers::fetch(uint32_t place, const Program& program, bool conditional, State& state) {
  const uint32_t* const words = program.words.data() + size_t(place) * 3;
  // Of the fetches only a texture's own numbers are known. A weight is not one when the place it is asked for is none.
  Size value = kAny;
  Result result;
  if (FetchOf(words) == Fetch::kVertexFetch) {
    uint32_t full[3] = {};
    const VertexFetchInstruction v = ParseVertexFetch(words, full);
    result = v.result;
    conditional |= v.predicated;
  } else {
    const TextureFetchInstruction t = ParseTextureFetch(words);
    result = t.result;
    conditional |= t.predicated;
    if (t.op == Fetch::kTextureFetch) value = kSmallTexture;
  }
  if (result.target != Target::kRegister) return;
  for (uint32_t c = 0; c < 4; ++c) {
    if (!(result.used_write_mask() >> c & 1)) continue;
    store(state, conditional, result.address, result.index, c, result.components[c] > kW ? Size(0) : value);
  }
}

namespace {

// The components of the first two operands that these components of the result come from. None for an operation whose
// result says nothing of them: a compare gives 0 or 1, of the others nothing is known.
uint32_t OperandComponents(Vector operation, uint32_t used) {
  switch (operation) {
    case Vector::kAdd: case Vector::kMul: case Vector::kMad: case Vector::kMax: case Vector::kMin: case Vector::kMaxA:
    case Vector::kFrc: case Vector::kTrunc: case Vector::kFloor: case Vector::kCndEq: case Vector::kCndGe:
    case Vector::kCndGt: return used;
    case Vector::kDp4: case Vector::kCube: case Vector::kMax4: return 0xF;
    case Vector::kDp3: return 7;
    case Vector::kDp2Add: return 3;
    case Vector::kDst: return used & 0xE;
    default: return 0;
  }
}

}  // namespace

void FiniteNumbers::alu(uint32_t place, const Program& program, bool conditional, State& state) {
  const AluInstruction i = ParseAlu(program.words.data() + size_t(place) * 3, program.vertex);
  if (i.is_nop()) return;
  conditional |= i.predicated;
  const auto of = [&](const Operand& o, uint32_t c) -> Size {
    if (o.component(c) > kW) return kOne;
    if (o.source == Source::kFloatConstant) {
      if (o.address == Address::kAbsolute) reads_[o.index % reads_.size()] |= uint8_t(1u << o.component(c));
      else reads_.fill(0xF);
      return kSmallConstant;
    }
    if (o.source != Source::kRegister) return kAny;
    if (o.address == Address::kAbsolute) return state.registers[o.index % kRegisters][o.component(c)];
    Size most = kOne;
    for (const auto& r : state.registers) most = std::max(most, r[o.component(c)]);
    return most;
  };
  const auto whole = [](Size a) { return std::max(a, kOne); };       // rounded to a whole number
  const auto part = [](Size a) { return a == kAny ? kAny : kOne; };  // what is behind its point

  // The vector operation. Of its operands only the components that the result comes from are looked at.
  Size a[4], b[4], d[4], v[4];
  uint8_t finite[2] = {};
  const uint32_t used = i.vector_result.used_result_components();
  const uint32_t from = used ? OperandComponents(i.vector, used) : 0;
  const uint32_t from_third = i.vector == Vector::kDp2Add ? from & 1 : from;
  for (uint32_t c = 0; c < 4; ++c) {
    a[c] = i.vector_operand_count > 0 && from >> c & 1 ? of(i.vector_operands[0], c) : kAny;
    b[c] = i.vector_operand_count > 1 && from >> c & 1 ? of(i.vector_operands[1], c) : kAny;
    d[c] = i.vector_operand_count > 2 && from_third >> c & 1 ? of(i.vector_operands[2], c) : kAny;
    finite[0] |= uint8_t((a[c] != kAny) << c);
    finite[1] |= uint8_t((b[c] != kAny) << c);
  }
  places_[place].vector[0] = finite[0];
  places_[place].vector[1] = finite[1];
  const auto dot = [&](uint32_t terms) {
    Size most = product(a[0], b[0]);
    for (uint32_t c = 1; c < terms; ++c) most = sum(most, product(a[c], b[c]));
    return most;
  };
  const Size largest = std::max({a[0], a[1], a[2], a[3]});
  for (uint32_t c = 0; c < 4; ++c) {
    switch (i.vector) {
      case Vector::kAdd: v[c] = sum(a[c], b[c]); break;
      case Vector::kMul: v[c] = product(a[c], b[c]); break;
      case Vector::kMad: v[c] = sum(product(a[c], b[c]), d[c]); break;
      case Vector::kMax: case Vector::kMin: case Vector::kMaxA: v[c] = std::max(a[c], b[c]); break;
      case Vector::kFrc: v[c] = part(a[c]); break;
      case Vector::kTrunc: v[c] = a[c]; break;
      case Vector::kFloor: v[c] = whole(a[c]); break;
      case Vector::kCndEq: case Vector::kCndGe: case Vector::kCndGt: v[c] = std::max(b[c], d[c]); break;
      case Vector::kSeq: case Vector::kSgt: case Vector::kSge: case Vector::kSne:
      case Vector::kKillEq: case Vector::kKillGt: case Vector::kKillGe: case Vector::kKillNe: v[c] = kOne; break;
      case Vector::kDp4: v[c] = dot(4); break;
      case Vector::kDp3: v[c] = dot(3); break;
      case Vector::kDp2Add: v[c] = sum(dot(2), d[0]); break;
      case Vector::kCube: v[c] = std::max(sum(largest, largest), Size(3)); break;  // twice an axis, or the face
      case Vector::kMax4: v[c] = largest; break;
      case Vector::kDst: v[c] = c == 0 ? kOne : c == 1 ? product(a[1], b[1]) : c == 2 ? a[2] : b[3]; break;
      default: v[c] = kAny; break;
    }
  }

  // The scalar operation: x and y as scalar_operation has them (alu.cpp), y the previous scalar where it takes that.
  Size x = kAny, y = kAny, s = kAny;
  switch (i.scalar) {
    case Scalar::kAdds: case Scalar::kSubs: case Scalar::kMuls: case Scalar::kMaxs: case Scalar::kMins:
    case Scalar::kMaxAs: case Scalar::kMaxAsf:
      x = of(i.scalar_operands[0], 0), y = of(i.scalar_operands[0], 1);
      break;
    case Scalar::kAddsPrev: case Scalar::kSubsPrev: case Scalar::kMulsPrev: case Scalar::kMulsc0: case Scalar::kMulsc1:
    case Scalar::kAddsc0: case Scalar::kAddsc1: case Scalar::kSubsc0: case Scalar::kSubsc1: case Scalar::kFrcs:
    case Scalar::kTruncs: case Scalar::kFloors: case Scalar::kExp:
      x = of(i.scalar_operands[0], 0);
      break;
    default: break;
  }
  switch (i.scalar) {
    case Scalar::kAddsPrev: case Scalar::kSubsPrev: case Scalar::kMulsPrev: y = state.previous; break;
    case Scalar::kMulsc0: case Scalar::kMulsc1: case Scalar::kAddsc0: case Scalar::kAddsc1: case Scalar::kSubsc0:
    case Scalar::kSubsc1: y = of(i.scalar_operands[1], 0); break;
    default: break;
  }
  places_[place].scalar = uint8_t((x != kAny) | (y != kAny) << 1);
  switch (i.scalar) {
    case Scalar::kAdds: case Scalar::kSubs: case Scalar::kAddsPrev: case Scalar::kSubsPrev: case Scalar::kAddsc0:
    case Scalar::kAddsc1: case Scalar::kSubsc0: case Scalar::kSubsc1: s = sum(x, y); break;
    case Scalar::kMuls: case Scalar::kMulsPrev: case Scalar::kMulsc0: case Scalar::kMulsc1: s = product(x, y); break;
    case Scalar::kMaxs: case Scalar::kMins: case Scalar::kMaxAs: case Scalar::kMaxAsf: s = std::max(x, y); break;
    case Scalar::kSeqs: case Scalar::kSgts: case Scalar::kSges: case Scalar::kSnes: case Scalar::kKillsEq:
    case Scalar::kKillsGt: case Scalar::kKillsGe: case Scalar::kKillsNe: case Scalar::kKillsOne: s = kOne; break;
    case Scalar::kFrcs: s = part(x); break;
    case Scalar::kTruncs: s = x; break;
    case Scalar::kFloors: s = whole(x); break;
    case Scalar::kExp: s = x <= 6 ? Size(1 << whole(x)) : kAny; break;
    case Scalar::kRetainPrev: s = state.previous; break;
    default: break;
  }

  const auto keep = [&](const Result& r, const Size (&value)[4]) {
    if (r.target != Target::kRegister) return;
    for (uint32_t c = 0; c < 4; ++c) {
      if (!(r.used_write_mask() >> c & 1)) continue;
      const bool one = r.components[c] > kW || r.clamped;
      store(state, conditional, r.address, r.index, c, one ? kOne : value[r.components[c]]);
    }
  };
  keep(i.vector_result, v);
  keep(i.scalar_result, {s, s, s, s});
  state.previous = conditional ? std::max(state.previous, s) : s;
}

}  // namespace bf_shaders::translate
