// The Xbox 360 GPU's shader microcode: its words, and its instructions taken apart for the translator (translator.h)
// and the analysis (analyze.h).
//
// A program is 3 words per place. The first places hold two control flow instructions each (48 bits), the places the
// exec instructions name hold one vertex fetch, texture fetch or ALU instruction (96 bits).
//
// The layouts and the meaning of the fields are Xenia's and ReXGlue's (BSD, NOTICE.md), VERIFIED against every shader
// of this game through the translations (test/). Standard C++20 only.
#pragma once

#include <bit>
#include <cstdint>
#include <vector>

namespace bf_shaders::translate {

inline constexpr uint32_t kMaxInterpolators = 16;
inline constexpr uint32_t kMaxColorTargets = 4;

// Bits `at` to `at + count - 1` of a word.
constexpr uint32_t Bits(uint32_t word, uint32_t at, uint32_t count) {
  return word >> at & (count == 32 ? ~0u : (1u << count) - 1);
}
constexpr int32_t SignedBits(uint32_t word, uint32_t at, uint32_t count) {
  return int32_t(word << (32 - at - count)) >> (32 - count);
}

// Control flow.

enum class Flow : uint32_t {
  kNop = 0, kExec = 1, kExecEnd = 2, kCondExec = 3, kCondExecEnd = 4, kCondExecPred = 5, kCondExecPredEnd = 6,
  kLoopStart = 7, kLoopEnd = 8, kCondCall = 9, kReturn = 10, kCondJmp = 11, kAlloc = 12, kCondExecPredClean = 13,
  kCondExecPredCleanEnd = 14, kMarkVsFetchDone = 15,
};

// When an exec, a jump or a call happens.
enum class When : uint8_t { kAlways, kBoolConstant, kPredicate };

// One control flow instruction. Which fields mean something depends on the opcode.
struct FlowInstruction {
  uint32_t word0 = 0, word1 = 0;  // 48 bits

  Flow op() const { return Flow(Bits(word1, 12, 4)); }
  bool is_exec() const {
    const Flow o = op();
    return (o >= Flow::kExec && o <= Flow::kCondExecPredEnd) || o == Flow::kCondExecPredClean ||
           o == Flow::kCondExecPredCleanEnd;
  }
  // The place of an exec's first instruction, and how many follow. 2 bits of `sequence` for each: bit 0 a fetch,
  // bit 1 wait for the one before.
  uint32_t exec_address() const { return Bits(word0, 0, 12); }
  uint32_t exec_count() const { return Bits(word0, 12, 3); }
  uint32_t exec_sequence() const { return Bits(word0, 16, 12); }
  bool exec_ends_program() const {
    const Flow o = op();
    return o == Flow::kExecEnd || o == Flow::kCondExecEnd || o == Flow::kCondExecPredEnd ||
           o == Flow::kCondExecPredCleanEnd;
  }
  // Where a loop, a jump or a call goes: a number of control flow instructions, not of places.
  uint32_t target() const { return Bits(word0, 0, 13); }
  bool loop_repeats() const { return Bits(word0, 13, 1) != 0; }
  uint32_t loop_constant() const { return Bits(word0, 16, 5); }
  bool loop_breaks_on_predicate() const { return Bits(word0, 21, 1) != 0; }
  // The bool constant or the predicate must be this for a conditional one to happen.
  bool condition() const { return Bits(word1, 10, 1) != 0; }
  uint32_t bool_constant() const { return Bits(word1, 2, 8); }
  When when() const;
};

// The control flow instructions of the first `pairs` places.
std::vector<FlowInstruction> UnpackFlow(const uint32_t* words, uint32_t pairs);

// Operands and results.

enum class Address : uint8_t { kAbsolute, kAddressRegister, kLoop };  // added to a register or constant number

enum class Source : uint8_t { kRegister, kFloatConstant, kVertexFetchConstant, kTextureFetchConstant };

// A component of a value, or 0 or 1.
enum Component : uint8_t { kX = 0, kY = 1, kZ = 2, kW = 3, kZero = 4, kOne = 5 };

struct Operand {
  Source source = Source::kRegister;
  uint32_t index = 0;
  Address address = Address::kAbsolute;
  bool negated = false, absolute = false;
  uint32_t count = 4;  // components in use. A component past them is the last one again.
  Component components[4] = {kX, kY, kZ, kW};

  Component component(uint32_t i) const { return components[i < count ? i : count - 1]; }
  bool in_order() const {
    return count == 4 && components[0] == kX && components[1] == kY && components[2] == kZ && components[3] == kW;
  }
  // The components in which both operands are the same value.
  uint32_t same_components(const Operand& other) const;
};

enum class Target : uint8_t {
  kNone, kRegister, kInterpolator, kPosition, kPointSizeEdgeFlagKillVertex, kExportAddress, kExportData, kColor, kDepth
};

struct Result {
  Target target = Target::kNone;
  uint32_t index = 0;
  Address address = Address::kAbsolute;
  bool clamped = false;  // to 0 to 1
  uint32_t written = 0;  // a bit per component, as the instruction has it
  Component components[4] = {kX, kY, kZ, kW};

  // The components the target has.
  uint32_t used_write_mask() const {
    const uint32_t count = target == Target::kNone                         ? 0
                           : target == Target::kPointSizeEdgeFlagKillVertex ? 3
                           : target == Target::kDepth                       ? 1
                                                                            : 4;
    return written & ((1u << count) - 1);
  }
  // The components of the operation's result that are stored anywhere.
  uint32_t used_result_components() const;
  // The components of the target that become 0 or 1, and which of them become 1.
  uint32_t used_constant_components(uint32_t& ones) const;
};

// Fetches.

enum class Fetch : uint32_t {
  kVertexFetch = 0, kTextureFetch = 1, kGetBorderColorFraction = 16, kGetComputedLod = 17, kGetGradients = 18,
  kGetWeights = 19, kSetLod = 24, kSetGradientsHorizontal = 25, kSetGradientsVertical = 26,
};

enum class VertexFormat : uint32_t {
  k_8_8_8_8 = 6, k_2_10_10_10 = 7, k_10_11_11 = 16, k_11_11_10 = 17, k_16_16 = 25, k_16_16_16_16 = 26,
  k_16_16_FLOAT = 31, k_16_16_16_16_FLOAT = 32, k_32 = 33, k_32_32 = 34, k_32_32_32_32 = 35, k_32_FLOAT = 36,
  k_32_32_FLOAT = 37, k_32_32_32_32_FLOAT = 38, k_32_32_32_FLOAT = 57,
};
// The words of an element that hold the used components, 0 for a format this is not. A bit per word.
uint32_t VertexFormatWords(VertexFormat format, uint32_t used_components);
uint32_t VertexFormatComponents(VertexFormat format);

enum class Dimension : uint32_t { k1D = 0, k2D = 1, k3DOrStacked = 2, kCube = 3 };
enum class Filter : uint32_t { kPoint = 0, kLinear = 1, kBaseMap = 2, kFromConstant = 3 };
inline constexpr uint32_t kAnisoFromConstant = 7;

inline constexpr Fetch FetchOf(const uint32_t* words) { return Fetch(Bits(words[0], 0, 5)); }

struct VertexFetchInstruction {
  bool mini = false;  // takes its address from the full fetch before it
  bool predicated = false, condition = false;
  Result result;
  Operand index;
  uint32_t fetch_constant = 0;          // of the full fetch
  uint32_t own_fetch_constant = 0;      // the one in the instruction's own words
  VertexFormat format = VertexFormat(0);
  int32_t offset = 0;                   // words
  uint32_t stride = 0;                  // words
  int32_t exp_adjust = 0;
  bool index_rounded = false, is_signed = false, is_integer = false;
  bool signed_zero_repeats = false;     // the signed repeating fraction mode: 0 clamps at minus one, 1 has no zero
};

struct TextureFetchInstruction {
  Fetch op = Fetch::kTextureFetch;
  Dimension dimension = Dimension::k1D;
  bool predicated = false, condition = false;
  Result result;                        // without a target for the instructions that set something
  Operand coordinates;
  uint32_t fetch_constant = 0;
  bool has_fetch_constant = false;
  bool fetch_valid_only = true, unnormalized = false, use_computed_lod = true, use_register_lod = false;
  bool use_register_gradients = false;
  Filter mag = Filter::kFromConstant, min = Filter::kFromConstant, mip = Filter::kFromConstant;
  Filter vol_mag = Filter::kFromConstant, vol_min = Filter::kFromConstant;
  uint32_t aniso = kAnisoFromConstant;
  float lod_bias = 0, offset_x = 0, offset_y = 0, offset_z = 0;

  // The components of the result this instruction does not leave 0.
  uint32_t non_zero_components() const;
};

// `previous_full` is the last full vertex fetch's words, changed when this is a full one.
VertexFetchInstruction ParseVertexFetch(const uint32_t* words, uint32_t previous_full[3]);
TextureFetchInstruction ParseTextureFetch(const uint32_t* words);

// ALU.

enum class Vector : uint32_t {
  kAdd = 0, kMul = 1, kMax = 2, kMin = 3, kSeq = 4, kSgt = 5, kSge = 6, kSne = 7, kFrc = 8, kTrunc = 9, kFloor = 10,
  kMad = 11, kCndEq = 12, kCndGe = 13, kCndGt = 14, kDp4 = 15, kDp3 = 16, kDp2Add = 17, kCube = 18, kMax4 = 19,
  kSetpEqPush = 20, kSetpNePush = 21, kSetpGtPush = 22, kSetpGePush = 23, kKillEq = 24, kKillGt = 25, kKillGe = 26,
  kKillNe = 27, kDst = 28, kMaxA = 29,
};

enum class Scalar : uint32_t {
  kAdds = 0, kAddsPrev = 1, kMuls = 2, kMulsPrev = 3, kMulsPrev2 = 4, kMaxs = 5, kMins = 6, kSeqs = 7, kSgts = 8,
  kSges = 9, kSnes = 10, kFrcs = 11, kTruncs = 12, kFloors = 13, kExp = 14, kLogc = 15, kLog = 16, kRcpc = 17,
  kRcpf = 18, kRcp = 19, kRsqc = 20, kRsqf = 21, kRsq = 22, kMaxAs = 23, kMaxAsf = 24, kSubs = 25, kSubsPrev = 26,
  kSetpEq = 27, kSetpNe = 28, kSetpGt = 29, kSetpGe = 30, kSetpInv = 31, kSetpPop = 32, kSetpClr = 33, kSetpRstr = 34,
  kKillsEq = 35, kKillsGt = 36, kKillsGe = 37, kKillsNe = 38, kKillsOne = 39, kSqrt = 40, kMulsc0 = 42, kMulsc1 = 43,
  kAddsc0 = 44, kAddsc1 = 45, kSubsc0 = 46, kSubsc1 = 47, kSin = 48, kCos = 49, kRetainPrev = 50,
};

struct AluInstruction {
  Vector vector = Vector::kAdd;
  Scalar scalar = Scalar::kRetainPrev;
  bool predicated = false, condition = false;
  Result vector_result;  // with the components an export sets to 0 or 1
  Result scalar_result;
  uint32_t vector_operand_count = 0, scalar_operand_count = 0;
  Operand vector_operands[3];
  Operand scalar_operands[2];

  bool vector_sets_predicate() const { return vector >= Vector::kSetpEqPush && vector <= Vector::kSetpGePush; }
  bool vector_kills() const { return vector >= Vector::kKillEq && vector <= Vector::kKillNe; }
  bool scalar_sets_predicate() const { return scalar >= Scalar::kSetpEq && scalar <= Scalar::kSetpRstr; }
  bool scalar_kills() const { return scalar >= Scalar::kKillsEq && scalar <= Scalar::kKillsOne; }
  // Nothing at all happens.
  bool is_nop() const {
    return scalar == Scalar::kRetainPrev && !scalar_result.used_write_mask() && !vector_result.used_write_mask() &&
           !vector_sets_predicate() && !vector_kills() && vector != Vector::kMaxA;
  }
  // The components of vector operand `i` (1 to 3) the operation reads to make these components of its result.
  uint32_t needed_components(uint32_t i, uint32_t used_result_components) const;
};

AluInstruction ParseAlu(const uint32_t* words, bool vertex_shader);

}  // namespace bf_shaders::translate
