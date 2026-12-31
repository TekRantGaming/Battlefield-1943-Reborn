// Tests of translate/zero_sign.h: which products of a program may give a zero of either sign. And of translate/finite.h:
// which of them need no test for a factor of 0 in a draw of small numbers.
//
//   test_zero_sign [--programs N] [--seed N] [--out <folder>] [<storage>...]
//
// Programs made at random, with jumps and loops, run here on the processor by the rules of translate/alu.cpp: once with
// +0 for every product with a factor of 0, as on the console, and then with a sign drawn at random for every zero of a
// product that ZeroSigns calls free. What such a program gives must be the same to the bit where something can tell the
// sign, and the same but for the sign of a zero elsewhere. The same again with every product free must give differences,
// or the test tells nothing.
//
// The same programs with small constants, and anything in the registers they begin with: with the shorter tests of the
// products that a pixel shader's module would name (matched.h) each must give the same. With large constants, or with no
// test at all, many must not.
//
// With a storage (NativeXRenderer's .pipelines) it counts the game's own shaders too, and with --out it writes the module
// of every translation in the first storage with native products there, for spirv-val.
#include <algorithm>
#include <array>
#include <bit>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <utility>
#include <random>
#include <string>
#include <vector>

#include "../../draw/src/ground_shaders.h"
#include "../matched.h"
#include "../spirv_module.h"
#include "../storage_reader.h"
#include "../translate/finite.h"
#include "../translate/microcode.h"
#include "../translate/translator.h"
#include "../translate/zero_sign.h"
#include "module_folder.h"

using namespace bf_shaders;
using namespace bf_shaders::translate;

namespace {

int failures = 0;

void check(bool ok, const char* what) {
  std::printf("%s\t%s\n", ok ? "pass" : "FAIL", what);
  failures += !ok;
}

using Random = std::mt19937_64;
uint32_t below(Random& random, uint32_t n) { return uint32_t(random() % n); }

// Programs.

struct Words {
  std::vector<uint32_t> flow, code;  // 2 words (48 bits) for each flow instruction, 3 for each other one

  void add_flow(uint32_t word0, uint32_t word1) { flow.insert(flow.end(), {word0, word1 & 0xFFFF}); }
  std::vector<uint32_t> whole() {
    if (flow.size() / 2 % 2) add_flow(0, 0);
    const uint32_t pairs = uint32_t(flow.size() / 4);
    std::vector<uint32_t> out;
    for (uint32_t i = 0; i < pairs; ++i) {
      uint32_t a0 = flow[i * 4], a1 = flow[i * 4 + 1], b0 = flow[i * 4 + 2], b1 = flow[i * 4 + 3];
      // The execs' places count from the program's start.
      auto place = [&](uint32_t& word0, uint32_t word1) {
        const uint32_t op = word1 >> 12;
        if (op >= 1 && op <= 6) word0 += pairs;
      };
      place(a0, a1);
      place(b0, b1);
      out.insert(out.end(), {a0, a1 | b0 << 16, b0 >> 16 | b1 << 16});
    }
    out.insert(out.end(), code.begin(), code.end());
    return out;
  }
};

// Any 96 bits are an ALU instruction. These have few registers, so that values meet, and no operation there is none.
std::array<uint32_t, 3> any_alu(Random& random, bool exports) {
  std::array<uint32_t, 3> w = {uint32_t(random()), uint32_t(random()), uint32_t(random())};
  auto put = [&](uint32_t word, uint32_t at, uint32_t count, uint32_t value) {
    const uint32_t mask = ((1u << count) - 1) << at;
    w[word] = (w[word] & ~mask) | (value << at & mask);
  };
  static constexpr uint32_t kScalars[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 25, 26,
                                          27, 28, 29, 30, 31, 32, 33, 34, 40, 42, 43, 44, 45, 46, 47, 48, 49, 50, 50, 50};
  static constexpr uint32_t kProducts[] = {1, 11, 15, 16, 17};  // vector operations with a product, more often than others
  put(2, 24, 5, below(random, 2) ? kProducts[below(random, 5)] : below(random, 24));
  put(0, 26, 6, kScalars[below(random, std::size(kScalars))]);
  put(0, 15, 1, exports);
  if (exports) {
    static constexpr uint32_t kTargets[] = {2, 3, 4, 8, 62, 62, 63};
    put(0, 0, 6, kTargets[below(random, std::size(kTargets))]);
  } else {
    put(0, 0, 6, below(random, 6));   // the vector result's register
    put(0, 8, 6, below(random, 6));   // the scalar one's
    if (below(random, 40)) put(0, 6, 1, 0);  // a register by the loop's number now and then
    if (below(random, 40)) put(0, 14, 1, 0);
  }
  for (uint32_t i = 0; i < 3; ++i) {  // the operands: registers 0 to 5 or constants 0 to 7
    const bool is_register = below(random, 4) != 0;
    put(2, 31 - i, 1, is_register);
    const uint32_t absolute = is_register && !below(random, 6), relative = is_register && !below(random, 60);
    put(2, 16 - i * 8, 8, is_register ? below(random, 6) | relative << 6 | absolute << 7 : below(random, 8));
  }
  put(1, 29, 3, 0);  // no constant by a register's value
  if (below(random, 4)) put(1, 28, 1, 0);  // under the predicate now and then
  put(0, 7, 1, !below(random, 8));
  return w;
}

std::vector<uint32_t> any_program(Random& random) {
  Words w;
  uint32_t places = 0;
  auto exec = [&](uint32_t op, uint32_t bits) {
    const uint32_t count = 1 + below(random, 6);
    w.add_flow(places | count << 12, op << 12 | bits);
    for (uint32_t i = 0; i < count; ++i) {
      const auto words = any_alu(random, !below(random, 4));
      w.code.insert(w.code.end(), words.begin(), words.end());
    }
    places += count;
  };
  const uint32_t parts = 1 + below(random, 4);
  for (uint32_t p = 0; p < parts; ++p) {
    switch (below(random, 6)) {
      case 0: {  // a loop, that a set or a clear predicate may leave
        const uint32_t start = uint32_t(w.flow.size() / 2);
        const uint32_t constant = below(random, 2), leaves = !below(random, 3);
        w.add_flow(0, 7u << 12);
        exec(1, 0);
        if (below(random, 2)) exec(5, below(random, 2) << 10);
        const uint32_t end = uint32_t(w.flow.size() / 2);
        w.add_flow((start + 1) | constant << 16 | leaves << 21, 8u << 12 | below(random, 2) << 10);
        w.flow[start * 2] = (end + 1) | constant << 16;
        break;
      }
      case 1: {  // a jump over an exec, by the predicate or always
        const uint32_t at = uint32_t(w.flow.size() / 2);
        w.add_flow(0, 11u << 12 | below(random, 2) << 10);
        exec(1, 0);
        w.flow[at * 2] = uint32_t(w.flow.size() / 2) | (below(random, 5) ? 1u << 14 : 1u << 13);
        break;
      }
      case 2: exec(5, below(random, 2) << 10); break;  // under the predicate
      default: exec(1, 0); break;
    }
  }
  exec(2, 0);
  return w.whole();
}

// The processor's run of a program, by the rules of translate/alu.cpp.

struct Out {
  float target[128][4] = {};  // by kind and number
  bool killed = false;
};

struct Machine {
  const Program& program;
  const float (&constants)[256][4];
  float registers[64][4] = {};
  float previous = 0;
  bool predicate = false;
  int loop_count[4] = {}, loop_at[4] = {}, loop_depth = 0;
  Out out;
  // The signs: null for +0 always. Else a product that is free by `told` (or every one) has any.
  Random* signs = nullptr;
  const ZeroSigns* free = nullptr;
  bool every = false;
  // The shorter tests, of the products free by `free`: null for whole ones. `none`: a product is never tested.
  const FiniteNumbers* finite = nullptr;
  bool none = false;
  uint32_t place = 0;

  Machine(const Program& p, const float (&c)[256][4]) : program(p), constants(c) {}

  float product(float a, float b, bool same, bool scalar, uint32_t c = 0) {
    if (same || none) return a * b;
    if (finite && !(free->told(place) & (scalar ? ZeroSigns::kScalar : ZeroSigns::kScalar - 1))) {
      const uint32_t of = scalar ? finite->scalar(place)
                                 : (finite->vector(place, 0) >> c & 1) | (finite->vector(place, 1) >> c & 1) << 1;
      if (of == 3) return a * b;
      if (of) return (of == 1 ? a : b) == 0 ? 0.0f : a * b;
    }
    const float value = a == 0 || b == 0 ? 0.0f : a * b;
    if (value != 0 || !signs) return value;
    const bool is_free = every || !(free->told(place) & (scalar ? ZeroSigns::kScalar : ZeroSigns::kScalar - 1));
    return !is_free ? value : below(*signs, 2) ? -0.0f : 0.0f;
  }
  uint32_t reg(const Operand& o) const { return o.address == Address::kAbsolute ? o.index : uint32_t(std::clamp(int(o.index) + aL(), 0, 63)); }
  int aL() const { return loop_depth ? loop_at[loop_depth - 1] : 0; }
  float read(const Operand& o, uint32_t c) const {
    const uint32_t from = o.component(c);
    float v = o.source == Source::kRegister ? registers[reg(o)][from] : constants[o.index & 255][from];
    if (o.absolute) v = std::fabs(v);
    return o.negated ? -v : v;
  }
  void write(const Result& r, const float (&value)[4]) {
    const uint32_t mask = r.used_write_mask();
    if (!mask) return;
    float* to;
    if (r.target == Target::kRegister) {
      to = registers[r.address == Address::kAbsolute ? r.index : uint32_t(std::clamp(int(r.index) + aL(), 0, 63))];
    } else {
      to = out.target[uint32_t(r.target) * 16 + r.index % 16];
    }
    for (uint32_t c = 0; c < 4; ++c) {
      if (!(mask >> c & 1)) continue;
      const Component from = r.components[c];
      float v = from == kZero ? 0.0f : from == kOne ? 1.0f : value[from];
      if (from <= kW && r.clamped) v = v > 0 ? std::min(v, 1.0f) : v == 0 ? v : 0.0f;  // the sign of a zero may stay
      to[c] = v;
    }
  }
  void kill(bool condition) { out.killed |= condition; }

  void alu(const AluInstruction& i) {
    if (i.is_nop() || (i.predicated && predicate != i.condition)) return;
    float v[4] = {}, s = previous;
    bool new_predicate = predicate, sets = false;
    const uint32_t used = i.vector_result.used_result_components();
    const uint32_t same = i.vector_operand_count >= 2 ? i.vector_operands[0].same_components(i.vector_operands[1]) : 0;
    if (used || i.vector_sets_predicate() || i.vector_kills()) {
      float a[4] = {}, b[4] = {}, d[4] = {};
      for (uint32_t c = 0; c < 4; ++c) {
        a[c] = read(i.vector_operands[0], c);
        if (i.vector_operand_count > 1) b[c] = read(i.vector_operands[1], c);
        if (i.vector_operand_count > 2) d[c] = read(i.vector_operands[2], c);
      }
      const uint32_t op = uint32_t(i.vector);
      auto dot = [&](uint32_t n) {
        float sum = 0;
        for (uint32_t c = 0; c < n; ++c) {
          const float p = product(a[c], b[c], same >> c & 1, false, c);
          sum = c ? sum + p : p;
        }
        return sum;
      };
      for (uint32_t c = 0; c < 4; ++c) {
        switch (i.vector) {
          case Vector::kAdd: v[c] = a[c] + b[c]; break;
          case Vector::kMul: v[c] = product(a[c], b[c], same >> c & 1, false, c); break;
          case Vector::kMad: v[c] = product(a[c], b[c], same >> c & 1, false, c) + d[c]; break;
          case Vector::kMax: case Vector::kMaxA: v[c] = a[c] >= b[c] ? a[c] : b[c]; break;
          case Vector::kMin: v[c] = a[c] < b[c] ? a[c] : b[c]; break;
          case Vector::kSeq: v[c] = a[c] == b[c]; break;
          case Vector::kSgt: v[c] = a[c] > b[c]; break;
          case Vector::kSge: v[c] = a[c] >= b[c]; break;
          case Vector::kSne: v[c] = a[c] != b[c]; break;
          case Vector::kFrc: v[c] = a[c] - std::floor(a[c]); break;
          case Vector::kTrunc: v[c] = std::trunc(a[c]); break;
          case Vector::kFloor: v[c] = std::floor(a[c]); break;
          case Vector::kCndEq: v[c] = a[c] == 0 ? b[c] : d[c]; break;
          case Vector::kCndGe: v[c] = a[c] >= 0 ? b[c] : d[c]; break;
          case Vector::kCndGt: v[c] = a[c] > 0 ? b[c] : d[c]; break;
          default: break;
        }
      }
      if (op >= 15 && op <= 17) {
        const float sum = dot(op == 15 ? 4 : op == 16 ? 3 : 2);
        for (float& c : v) c = op == 17 ? sum + d[0] : sum;
      } else if (i.vector == Vector::kCube) {
        cube(a[2], a[3], a[0], v);
      } else if (i.vector == Vector::kMax4) {
        float most = a[0];
        for (uint32_t c = 1; c < 4; ++c) most = std::isnan(most) || a[c] >= most ? a[c] : most;
        for (float& c : v) c = most;
      } else if (i.vector_sets_predicate()) {
        auto holds = [&](float x) { return op == 20 ? x == 0 : op == 21 ? x != 0 : op == 22 ? x > 0 : x >= 0; };
        new_predicate = a[3] == 0 && holds(b[3]);
        sets = true;
        for (float& c : v) c = (a[0] == 0 && holds(b[0]) ? -1.0f : a[0]) + 1.0f;
      }
    }
    s = scalar(i, new_predicate, sets);
    if (keeps_previous(i)) s = previous; else previous = s;
    write(i.vector_result, v);
    const float all[4] = {s, s, s, s};
    write(i.scalar_result, all);
    if (sets) predicate = new_predicate;
  }
  static bool keeps_previous(const AluInstruction& i) { return i.scalar == Scalar::kRetainPrev; }

  // The face of a cube a direction goes through: (t, s, twice the major axis, the face).
  static void cube(float x, float y, float z, float (&v)[4]) {
    if (std::fabs(z) >= std::fabs(x) && std::fabs(z) >= std::fabs(y)) {
      v[0] = -y, v[1] = z < 0 ? -x : x, v[2] = 2 * z, v[3] = z < 0 ? 5.0f : 4.0f;
    } else if (std::fabs(y) >= std::fabs(x)) {
      v[0] = y < 0 ? -z : z, v[1] = x, v[2] = 2 * y, v[3] = y < 0 ? 3.0f : 2.0f;
    } else {
      v[0] = -y, v[1] = x < 0 ? z : -z, v[2] = 2 * x, v[3] = x < 0 ? 1.0f : 0.0f;
    }
  }

  float scalar(const AluInstruction& i, bool& new_predicate, bool& sets) {
    if (!i.scalar_operand_count) {
      if (i.scalar == Scalar::kSetpClr) {
        new_predicate = false, sets = true;
        return FLT_MAX;
      }
      return previous;
    }
    const Operand& o = i.scalar_operands[0];
    const float a = read(o, 0);
    const bool pair_same = o.component(0) == o.component(1);
    const float b = i.scalar_operand_count == 2 ? read(i.scalar_operands[1], 0) : read(o, 1);
    auto set = [&](bool p) { new_predicate = p, sets = true; };
    auto finite = [](float x, bool to_zero) {
      if (!std::isinf(x)) return x;
      return to_zero ? std::copysign(0.0f, x) : std::copysign(FLT_MAX, x);
    };
    switch (i.scalar) {
      case Scalar::kAdds: case Scalar::kAddsc0: case Scalar::kAddsc1: return a + b;
      case Scalar::kSubs: case Scalar::kSubsc0: case Scalar::kSubsc1: return a - b;
      case Scalar::kAddsPrev: return a + previous;
      case Scalar::kSubsPrev: return a - previous;
      case Scalar::kMuls: return product(a, b, pair_same, true);
      case Scalar::kMulsPrev: return product(a, previous, false, true);
      case Scalar::kMulsPrev2:
        if (previous == -FLT_MAX || !(-std::fabs(previous) >= -FLT_MAX) || !(-std::fabs(b) >= -FLT_MAX) || !(b > 0)) return -FLT_MAX;
        return a == 0 || previous == 0 ? 0.0f : a * previous;
      case Scalar::kMulsc0: case Scalar::kMulsc1:
        return product(a, b, (o.same_components(i.scalar_operands[1]) & 1) != 0, true);
      case Scalar::kMaxs: return a >= b ? a : b;
      case Scalar::kMins: return a < b ? a : b;
      case Scalar::kSeqs: return a == 0;
      case Scalar::kSgts: return a > 0;
      case Scalar::kSges: return a >= 0;
      case Scalar::kSnes: return a != 0;
      case Scalar::kFrcs: return a - std::floor(a);
      case Scalar::kTruncs: return std::trunc(a);
      case Scalar::kFloors: return std::floor(a);
      case Scalar::kExp: return std::exp2(a);
      case Scalar::kLog: return std::log2(a);
      case Scalar::kLogc: return std::log2(a) == -std::numeric_limits<float>::infinity() ? -FLT_MAX : std::log2(a);
      case Scalar::kRcp: return 1 / a;
      case Scalar::kRcpc: return finite(1 / a, false);
      case Scalar::kRcpf: return finite(1 / a, true);
      case Scalar::kRsq: return 1 / std::sqrt(a);
      case Scalar::kRsqc: return finite(1 / std::sqrt(a), false);
      case Scalar::kRsqf: return finite(1 / std::sqrt(a), true);
      case Scalar::kSqrt: return std::sqrt(a);
      case Scalar::kSin: return std::sin(a);
      case Scalar::kCos: return std::cos(a);
      case Scalar::kSetpEq: set(a == 0); return a == 0 ? 0.0f : 1.0f;
      case Scalar::kSetpNe: set(a != 0); return a != 0 ? 0.0f : 1.0f;
      case Scalar::kSetpGt: set(a > 0); return a > 0 ? 0.0f : 1.0f;
      case Scalar::kSetpGe: set(a >= 0); return a >= 0 ? 0.0f : 1.0f;
      case Scalar::kSetpInv: set(a == 1); return a == 1 ? 0.0f : a == 0 ? 1.0f : a;
      case Scalar::kSetpPop: set(a - 1 <= 0); return a - 1 <= 0 ? 0.0f : a - 1;
      case Scalar::kSetpRstr: set(a == 0); return a == 0 ? 0.0f : a;
      default: return 0;
    }
  }

  // At most so many control flow instructions: a program made at random may never end.
  void run() {
    const std::vector<FlowInstruction> flow = UnpackFlow(program.words.data(), program.flow_pairs);
    static constexpr int kTurns[2] = {3, 0};
    for (uint32_t at = 0, steps = 0; at < flow.size() && steps < 400; ++steps) {
      const FlowInstruction& f = flow[at];
      ++at;
      const bool happens = f.when() != When::kPredicate || predicate == f.condition();
      if (f.is_exec()) {
        if (!happens) continue;
        for (uint32_t k = 0; k < f.exec_count(); ++k) {
          place = f.exec_address() + k;
          alu(ParseAlu(program.words.data() + size_t(place) * 3, program.vertex));
        }
        if (f.exec_ends_program()) return;
      } else if (f.op() == Flow::kCondJmp) {
        if (happens) at = f.target();
      } else if (f.op() == Flow::kLoopStart) {
        const int turns = kTurns[f.loop_constant() & 1];
        if (!turns || loop_depth == 4) {
          at = f.target();
        } else {
          loop_count[loop_depth] = turns, loop_at[loop_depth] = 0, ++loop_depth;
        }
      } else if (f.op() == Flow::kLoopEnd && loop_depth) {
        const bool left = f.loop_breaks_on_predicate() && predicate == f.condition();
        if (--loop_count[loop_depth - 1] > 0 && !left) {
          ++loop_at[loop_depth - 1];
          at = f.target();
        } else {
          --loop_depth;
        }
      }
    }
  }
};

bool same_value(float a, float b, bool to_the_bit) {
  if (std::isnan(a) || std::isnan(b)) return std::isnan(a) && std::isnan(b);
  return to_the_bit ? std::bit_cast<uint32_t>(a) == std::bit_cast<uint32_t>(b) : a == b;
}

bool same_output(const Out& a, const Out& b) {
  if (a.killed != b.killed) return false;
  for (uint32_t t = 0; t < 128; ++t) {
    const Target target = Target(t / 16);
    if (target == Target::kRegister) continue;
    for (uint32_t c = 0; c < 4; ++c) {
      const bool free = target == Target::kPosition ? c != 3 : target == Target::kInterpolator;
      if (!same_value(a.target[t][c], b.target[t][c], !free)) return false;
    }
  }
  return true;
}

void random_programs(uint32_t programs, uint64_t seed) {
  Random random(seed);
  uint32_t wrong = 0, power = 0, free_products = 0, told_products = 0, refused = 0;
  for (uint32_t n = 0; n < programs; ++n) {
    const std::vector<uint32_t> words = any_program(random);
    Program program;
    std::string error;
    if (!Analyze(ShaderType::kVertex, words.data(), words.size(), program, &error)) {
      ++refused;
      continue;
    }
    const ZeroSigns signs(program);
    static constexpr float kValues[] = {0.0f, -0.0f, 0.0f, -0.0f, 1.0f, -1.0f, 0.5f, 2.0f, -3.0f, 1e30f, -1e30f, 1e-30f,
                                        std::numeric_limits<float>::infinity()};
    static float constants[256][4];
    for (uint32_t i = 0; i < 8; ++i) {
      for (float& c : constants[i]) c = kValues[below(random, std::size(kValues))];
    }
    for (uint32_t k = program.flow_pairs; k < words.size() / 3; ++k) {
      const AluInstruction alu = ParseAlu(words.data() + k * 3, true);
      const bool vector = alu.vector == Vector::kMul || alu.vector == Vector::kMad || alu.vector == Vector::kDp4 ||
                          alu.vector == Vector::kDp3 || alu.vector == Vector::kDp2Add;
      if (vector && alu.vector_result.used_result_components()) ++(signs.told(k) & 0xF ? told_products : free_products);
    }
    bool differs = false, differs_with_every = false;
    for (uint32_t turn = 0; turn < 12; ++turn) {
      float start[64][4] = {};
      for (uint32_t r = 0; r < 6; ++r) {
        for (float& c : start[r]) c = kValues[below(random, std::size(kValues))];
      }
      auto play = [&](Random* with, bool every) {
        Machine machine{program, constants};
        std::memcpy(machine.registers, start, sizeof(start));
        machine.signs = with;
        machine.free = &signs;
        machine.every = every;
        machine.run();
        return machine.out;
      };
      const Out plain = play(nullptr, false);
      differs |= !same_output(plain, play(&random, false));
      differs_with_every |= !same_output(plain, play(&random, true));
    }
    wrong += differs;
    power += differs_with_every;
  }
  std::printf("%u programs: %u gave something else with other signs for the free zeros; with every zero free %u did; %u vector "
              "products free, %u told; %u refused\n",
              programs, wrong, power, free_products, told_products, refused);
  check(!wrong, "no program made at random tells the sign of a zero that is called free");
  check(power > programs / 50, "and many would tell it if every zero were free");
  check(free_products && told_products && !refused, "both kinds of products are in them");
}

// The shorter tests: the products of a draw whose constants are small.
void random_products(uint32_t programs, uint64_t seed) {
  Random random(seed);
  uint32_t wrong = 0, wrong_large = 0, wrong_none = 0, products[4] = {}, reads = 0;
  constexpr float kLargest = float(1 << kSmallConstant), kEndless = std::numeric_limits<float>::infinity();
  const float below_it = std::nextafter(kLargest, 0.0f);
  const float small[] = {0.0f, -0.0f, 0.0f, 1.0f, -1.0f, 0.5f, 2.0f, -3.0f, 1e-30f, below_it, -below_it};
  const float any[] = {0.0f, -0.0f, 0.0f, 1.0f, -1.0f, 0.5f, 1e30f, -1e30f, 1e-30f, kEndless, -kEndless,
                       std::numeric_limits<float>::quiet_NaN()};
  for (uint32_t n = 0; n < programs; ++n) {
    const std::vector<uint32_t> words = any_program(random);
    Program program;
    std::string error;
    if (!Analyze(ShaderType::kVertex, words.data(), words.size(), program, &error)) continue;
    const ZeroSigns signs(program);
    const FiniteNumbers finite(program);
    for (uint32_t k = program.flow_pairs; k < words.size() / 3; ++k) {
      const AluInstruction alu = ParseAlu(words.data() + k * 3, true);
      if (alu.vector != Vector::kMul && alu.vector != Vector::kMad) continue;
      for (uint32_t c = 0; c < 4; ++c) {
        if (!(alu.vector_result.used_result_components() >> c & 1)) continue;
        ++products[signs.told(k) & 0xF ? 0 : (finite.vector(k, 0) >> c & 1) | (finite.vector(k, 1) >> c & 1) << 1];
      }
    }
    for (uint32_t i = 0; i < 8; ++i) reads += uint32_t(std::popcount(finite.reads()[i]));
    bool differs[3] = {};
    for (uint32_t turn = 0; turn < 12; ++turn) {
      static float constants[2][256][4];
      for (uint32_t i = 0; i < 8; ++i) {
        for (uint32_t c = 0; c < 4; ++c) {
          // What no test relies on may be anything.
          const bool read = finite.reads()[i] >> c & 1;
          constants[0][i][c] = read ? small[below(random, std::size(small))] : any[below(random, std::size(any))];
          constants[1][i][c] = any[below(random, std::size(any))];
        }
      }
      float start[64][4] = {};
      for (uint32_t r = 0; r < 6; ++r) {
        for (float& c : start[r]) c = any[below(random, std::size(any))];
      }
      auto play = [&](bool large, bool shorter, bool none) {
        Machine machine{program, constants[large]};
        std::memcpy(machine.registers, start, sizeof(start));
        machine.free = &signs;
        if (shorter) machine.finite = &finite;
        machine.none = none;
        machine.run();
        return machine.out;
      };
      const Out plain = play(false, false, false);
      differs[0] |= !same_output(plain, play(false, true, false));
      differs[1] |= !same_output(play(true, false, false), play(true, true, false));
      differs[2] |= !same_output(plain, play(false, false, true));
    }
    wrong += differs[0], wrong_large += differs[1], wrong_none += differs[2];
  }
  std::printf("%u programs with small constants: %u gave something else with the shorter tests; with large ones %u did, "
              "and with no test at all %u. Of the vector products %u keep the test, %u and %u ask for one factor, %u for "
              "none. %.1f of a program's 32 numbers have to be small\n",
              programs, wrong, wrong_large, wrong_none, products[0], products[1], products[2], products[3],
              double(reads) / programs);
  check(reads > programs && reads < 31 * programs, "it takes some of the constants to be small, and not all");
  check(!wrong, "no program made at random tells a shorter test from the whole one while its constants are small");
  check(wrong_large > programs / 100, "and many would with large constants");
  check(wrong_none > programs / 20, "and with no test at all");
  check(products[0] && products[1] && products[2] && products[3], "every kind of product is in them");
}

// The game's shaders.

struct Count {
  uint32_t shaders = 0, with_told = 0, products = 0, told = 0, inputs = 0;
};

// Every translation of the storage with native products, one file each.
void write_modules(const StorageContents& contents, const std::map<std::pair<uint8_t, uint64_t>, Program>& programs,
                   const std::filesystem::path& folder) {
  DeviceFacts facts;
  facts.api_version = 1u << 22 | 3u << 12;
  facts.max_storage_buffer_range = UINT32_MAX;
  facts.shader_clip_distance = facts.float_preserve = facts.float_controls_2 = facts.multiplies_as_console = true;
  const Translator translator(ConfigFor(facts, 1.5f, 1.5f, 0));
  facts.own_slopes = true;
  const Translator own_slopes(ConfigFor(facts, 1.5f, 1.5f, 0));
  facts.short_ways = facts.exact_tiles = true;
  const Translator as_game(ConfigFor(facts, 1.5f, 1.5f, 0));
  std::filesystem::create_directories(folder);
  uint32_t written = 0, refused = 0, slopes = 0, reads = 0;
  const auto count = [](const std::vector<uint32_t>& module, uint32_t op) {
    uint32_t n = 0;
    spirv::ForEach(module.data(), module.size(), [&](const spirv::Instruction& i) { n += i.op() == op; });
    return n;
  };
  bool good = true;
  for (const StoredTranslation& t : contents.translations) {
    const auto program = programs.find({t.type, t.hash});
    if (program == programs.end()) continue;
    std::vector<uint32_t> module;
    std::string error;
    const bool ground = !program->second.vertex && bf::render::draw::quad_predication(t.hash);
    if (!translator.translate(program->second, t.modification, ground, module, &error)) {
      ++refused;
      continue;
    }
    char name[64];
    std::snprintf(name, sizeof(name), "%s_%016llX_%016llX.spv", t.type ? "ps" : "vs", (unsigned long long)t.hash,
                  (unsigned long long)t.modification);
    test::put_module(folder, name, module);
    ++written;
    std::vector<uint32_t> own;
    good &= own_slopes.translate(program->second, t.modification, ground, own, &error);
    // Each read stays one read. A fetch has two, of the unsigned and of the signed image, which shared their slopes.
    const uint32_t taken = count(own, spirv::OpImageSampleImplicitLod);
    good &= count(module, spirv::OpImageSampleImplicitLod) == 0 && (taken == 0) == (own == module) &&
            (t.type == 1 || taken == 0) &&
            taken + count(own, spirv::OpImageSampleExplicitLod) == count(module, spirv::OpImageSampleExplicitLod) &&
            count(own, spirv::OpDPdxCoarse) + taken / 2 == count(module, spirv::OpDPdxCoarse);
    slopes += taken != 0, reads += taken;
    good &= as_game.translate(program->second, t.modification, ground, own, &error);  // test_short_ways and test_tile_index look at it
    if (own != module) test::put_module(folder, std::string("short_") + name, own);
  }
  test::say_modules();
  std::printf("%u of them read with the card's own slopes, %u reads\n", slopes, reads);
  check(good && slopes, "a read with the card's own slopes is the same read otherwise");
  std::printf("%u modules with native products written, %u forms refused\n", written, refused);
  check(written != 0, "modules with native products are made");
}

void count_storage(const char* path, const std::filesystem::path& modules) {
  StorageContents contents;
  std::string error;
  if (!ReadStorage(path, contents, &error)) {
    std::printf("%s: %s\n", path, error.c_str());
    check(false, "the storage is read");
    return;
  }
  Count of[2];
  std::map<std::pair<uint8_t, uint64_t>, Program> seen;
  uint32_t inputs_by_component[16][4] = {};
  for (const StoredShader& shader : contents.shaders) {
    if (seen.count({shader.type, shader.hash})) continue;
    std::vector<uint32_t> words = shader.ucode;
    for (uint32_t& w : words) w = w >> 24 | (w >> 8 & 0xFF00) | (w << 8 & 0xFF0000) | w << 24;
    Program program;
    if (!Analyze(ShaderType(shader.type), words.data(), words.size(), program, &error)) continue;
    seen.emplace(std::pair(shader.type, shader.hash), program);
    const ZeroSigns signs(program);
    Count& c = of[program.vertex ? 0 : 1];
    ++c.shaders;
    uint32_t told = 0;
    const std::vector<FlowInstruction> flow = UnpackFlow(words.data(), program.flow_pairs);
    for (const FlowInstruction& f : flow) {
      if (!f.is_exec()) continue;
      uint32_t sequence = f.exec_sequence();
      for (uint32_t k = 0; k < f.exec_count(); ++k, sequence >>= 2) {
        if (sequence & 1) continue;
        const uint32_t place = f.exec_address() + k;
        const AluInstruction alu = ParseAlu(words.data() + size_t(place) * 3, program.vertex);
        const uint32_t used = alu.vector_result.used_result_components();
        uint32_t n = 0;
        if (used) {
          const uint32_t different = ~alu.vector_operands[0].same_components(alu.vector_operands[1]);
          switch (alu.vector) {
            case Vector::kMul: case Vector::kMad: n = uint32_t(std::popcount(used & different)); break;
            case Vector::kDp4: n = uint32_t(std::popcount(0xFu & different)); break;
            case Vector::kDp3: n = uint32_t(std::popcount(0x7u & different)); break;
            case Vector::kDp2Add: n = uint32_t(std::popcount(0x3u & different)); break;
            default: break;
          }
        }
        c.products += n;
        if (signs.told(place) & 0xF) told += n;
        const bool scalar = alu.scalar == Scalar::kMuls ? alu.scalar_operands[0].component(0) != alu.scalar_operands[0].component(1)
                                                         : alu.scalar == Scalar::kMulsPrev || alu.scalar == Scalar::kMulsc0 ||
                                                               alu.scalar == Scalar::kMulsc1;
        c.products += scalar;
        if (scalar && signs.told(place) & ZeroSigns::kScalar) ++told;
      }
    }
    c.told += told;
    c.with_told += told != 0;
    bool any = false;
    for (uint32_t r = 0; r < 16; ++r) {
      for (uint32_t k = 0; k < 4; ++k) {
        if (!(signs.inputs()[r] >> k & 1)) continue;
        any = true;
        if (program.vertex) continue;
        ++inputs_by_component[r][k];
      }
    }
    c.inputs += any;
  }
  for (uint32_t v = 0; v < 2; ++v) {
    const Count& c = of[v];
    std::printf("%s shaders: %u, with %u products of different factors; the sign of a zero may be told for %u of them, in %u "
                "shaders; of an input in %u shaders\n",
                v ? "pixel" : "vertex", c.shaders, c.products, c.told, c.with_told, c.inputs);
  }
  for (uint32_t r = 0; r < 16; ++r) {
    for (uint32_t k = 0; k < 4; ++k) {
      if (inputs_by_component[r][k]) std::printf("  pixel shaders that may tell it of r%u.%c: %u\n", r, "xyzw"[k], inputs_by_component[r][k]);
    }
  }
  check(of[0].shaders && of[1].shaders, "the storage has shaders of both kinds");
  if (!modules.empty()) write_modules(contents, seen, modules);
}

}  // namespace

int main(int argc, char** argv) {
  uint32_t programs = 20000;
  uint64_t seed = 1;
  std::vector<const char*> storages;
  std::filesystem::path modules;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--programs") && i + 1 < argc) programs = uint32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--seed") && i + 1 < argc) seed = uint64_t(std::atoll(argv[++i]));
    else if (!std::strcmp(argv[i], "--out") && i + 1 < argc) modules = argv[++i];
    else storages.push_back(argv[i]);
  }
  random_programs(programs, seed);
  random_products(programs, seed + 1000);
  for (const char* path : storages) count_storage(path, std::exchange(modules, {}));
  std::printf(failures ? "%d FAILED\n" : "all passed\n", failures);
  return failures;
}
