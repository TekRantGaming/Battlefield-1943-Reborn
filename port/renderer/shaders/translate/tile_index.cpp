// The fetch that asks which tile of a larger texture a square of the ground has: see tile_index.h.

#include "tile_index.h"

#include <algorithm>
#include <array>

#include "microcode.h"

namespace bf_shaders::translate {

namespace {

constexpr uint32_t kNothing = UINT32_MAX, kRegisters = 64;

// How a number came about, as far as it matters here. Each number the program makes is one of these.
struct Number {
  enum Kind : uint8_t {
    kUnknown,   // anything else
    kConstant,
    kTexel,     // read by the fetch at place `a`
    kScaled,    // `a` times a constant
    kFraction,  // of `a`
    kSum,       // `a` and `b`
  } kind = kUnknown;
  uint32_t a = kNothing, b = kNothing;
};

struct IndexFetch {
  uint32_t place = 0;
  uint32_t coordinates[2] = {};  // the numbers it was given
};

class Search {
 public:
  explicit Search(const Program& program) : program_(program) {
    for (auto& r : registers_) {
      for (uint32_t& n : r) n = unknown();
    }
    previous_ = unknown();
  }

  // Straight through the program, as if everything in it happened once: some shaders have all of this behind a condition.
  std::vector<uint32_t> run() {
    for (const FlowInstruction& f : UnpackFlow(program_.words.data(), program_.flow_pairs)) {
      if (!f.is_exec()) continue;
      uint32_t sequence = f.exec_sequence();
      for (uint32_t k = 0; k < f.exec_count(); ++k, sequence >>= 2) {
        const uint32_t place = f.exec_address() + k;
        const uint32_t* words = program_.words.data() + size_t(place) * 3;
        if (!(sequence & 1)) {
          alu(ParseAlu(words, program_.vertex));
        } else if (FetchOf(words) == Fetch::kVertexFetch) {
          uint32_t full[3] = {};
          forget(ParseVertexFetch(words, full).result);
        } else {
          fetch(place, ParseTextureFetch(words));
        }
      }
    }
    std::sort(found_.begin(), found_.end());
    found_.erase(std::unique(found_.begin(), found_.end()), found_.end());
    return std::move(found_);
  }

 private:
  uint32_t make(Number::Kind kind, uint32_t a = kNothing, uint32_t b = kNothing) {
    numbers_.push_back({kind, a, b});
    return uint32_t(numbers_.size() - 1);
  }
  uint32_t unknown() { return make(Number::kUnknown); }
  Number::Kind kind(uint32_t n) const { return numbers_[n].kind; }

  uint32_t read(const Operand& o, uint32_t component) {
    if (o.source == Source::kFloatConstant) return make(Number::kConstant);
    const Component c = o.component(component);
    if (c > kW) return make(Number::kConstant);
    if (o.source != Source::kRegister || o.address != Address::kAbsolute || o.index >= kRegisters) return unknown();
    if (o.negated || o.absolute) return unknown();
    return registers_[o.index][c];
  }

  uint32_t product(uint32_t a, uint32_t b) {
    if (kind(a) == Number::kConstant && kind(b) == Number::kConstant) return a;
    if (kind(b) == Number::kConstant) return make(Number::kScaled, a);
    if (kind(a) == Number::kConstant) return make(Number::kScaled, b);
    return unknown();
  }
  uint32_t sum(uint32_t a, uint32_t b) { return make(Number::kSum, a, b); }

  void forget(const Result& r) {
    if (r.target != Target::kRegister) return;
    for (uint32_t index = 0; index < kRegisters; ++index) {
      if (r.address == Address::kAbsolute && index != r.index) continue;
      for (uint32_t c = 0; c < 4; ++c) {
        if (r.used_write_mask() >> c & 1) registers_[index][c] = unknown();
      }
    }
  }
  // The four numbers an operation made go where the result says.
  void write(const Result& r, const std::array<uint32_t, 4>& made) {
    forget(r);
    if (r.clamped || r.target != Target::kRegister || r.address != Address::kAbsolute || r.index >= kRegisters) return;
    for (uint32_t c = 0; c < 4; ++c) {
      if (!(r.used_write_mask() >> c & 1)) continue;
      registers_[r.index][c] = r.components[c] > kW ? make(Number::kConstant) : made[r.components[c]];
    }
  }

  void alu(const AluInstruction& i) {
    std::array<uint32_t, 4> vector;
    for (uint32_t c = 0; c < 4; ++c) {
      auto in = [&](uint32_t operand) { return read(i.vector_operands[operand], c); };
      switch (i.vector) {
        case Vector::kAdd: vector[c] = sum(in(0), in(1)); break;
        case Vector::kMul: vector[c] = product(in(0), in(1)); break;
        case Vector::kMad: vector[c] = sum(product(in(0), in(1)), in(2)); break;
        case Vector::kFrc: vector[c] = make(Number::kFraction, in(0)); break;
        case Vector::kMax: case Vector::kMin: vector[c] = in(0) == in(1) ? in(0) : unknown(); break;
        default: vector[c] = unknown();
      }
    }
    uint32_t scalar = unknown();
    const uint32_t a = read(i.scalar_operands[0], 0);
    const uint32_t b = i.scalar_operand_count > 1 ? read(i.scalar_operands[1], 0) : read(i.scalar_operands[0], 1);
    switch (i.scalar) {
      case Scalar::kAdds: case Scalar::kAddsc0: case Scalar::kAddsc1: scalar = sum(a, b); break;
      case Scalar::kMuls: case Scalar::kMulsc0: case Scalar::kMulsc1: scalar = product(a, b); break;
      case Scalar::kAddsPrev: scalar = sum(a, previous_); break;
      case Scalar::kMulsPrev: scalar = product(a, previous_); break;
      case Scalar::kMaxs: case Scalar::kMins: scalar = a == b ? a : unknown(); break;
      case Scalar::kFrcs: scalar = make(Number::kFraction, a); break;
      case Scalar::kRetainPrev: scalar = previous_; break;
      default: break;
    }
    write(i.vector_result, vector);
    write(i.scalar_result, {scalar, scalar, scalar, scalar});
    previous_ = scalar;
  }

  // Whether `n` is a sum of texels of the fetch at `place` and a fraction of a multiple of `coordinate`, each perhaps
  // times a constant and with constants added.
  void parts(uint32_t n, const IndexFetch& index, uint32_t coordinate, bool& texel, bool& fraction, uint32_t depth) const {
    if (n == kNothing || !depth) return;
    const Number& number = numbers_[n];
    if (number.kind == Number::kTexel) texel |= number.a == index.place;
    if (number.kind == Number::kFraction) {
      const Number& of = numbers_[number.a];
      fraction |= of.kind == Number::kScaled && of.a == coordinate;
    }
    if (number.kind != Number::kScaled && number.kind != Number::kSum) return;
    parts(number.a, index, coordinate, texel, fraction, depth - 1);
    if (number.kind == Number::kSum) parts(number.b, index, coordinate, texel, fraction, depth - 1);
  }

  void fetch(uint32_t place, const TextureFetchInstruction& t) {
    if (t.op != Fetch::kTextureFetch || t.dimension != Dimension::k2D) return forget(t.result);
    const uint32_t at[2] = {read(t.coordinates, 0), read(t.coordinates, 1)};
    for (const IndexFetch& index : fetches_) {
      bool texel[2] = {}, fraction[2] = {};
      for (uint32_t c = 0; c < 2; ++c) parts(at[c], index, index.coordinates[c], texel[c], fraction[c], 8);
      if (texel[0] && texel[1] && fraction[0] && fraction[1]) found_.push_back(index.place);
    }
    const bool plain = !t.unnormalized && t.offset_x == 0.0f && t.offset_y == 0.0f && t.coordinates.source == Source::kRegister;
    if (plain) fetches_.push_back({place, {at[0], at[1]}});
    std::array<uint32_t, 4> made;
    for (uint32_t& n : made) n = make(Number::kTexel, place);
    write(t.result, made);
  }

  const Program& program_;
  std::vector<Number> numbers_;
  std::vector<IndexFetch> fetches_;
  std::vector<uint32_t> found_;
  uint32_t registers_[kRegisters][4] = {};
  uint32_t previous_ = 0;
};

}  // namespace

std::vector<uint32_t> FindTileIndexFetches(const Program& program) {
  return program.vertex ? std::vector<uint32_t>() : Search(program).run();
}

}  // namespace bf_shaders::translate
