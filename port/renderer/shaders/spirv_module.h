// Reading and writing SPIR-V modules, word by word: for our translator (translate/), for the shaders made from a
// finished translation (variants.h) and for the tests. Opcodes and numbers are the SPIR-V specification's.
// Standard C++20 only.
#pragma once

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace bf_shaders::spirv {

inline constexpr uint32_t kMagic = 0x07230203;
// Words of a module's header: the magic number, the version, the generator, the bound of the ids, 0.
inline constexpr size_t kHeaderWords = 5;
inline constexpr size_t kBoundWord = 3;

enum Op : uint32_t {
  OpSourceContinued = 2, OpSource = 3, OpSourceExtension = 4, OpName = 5, OpMemberName = 6, OpString = 7,
  OpExtension = 10, OpExtInstImport = 11, OpExtInst = 12, OpMemoryModel = 14, OpEntryPoint = 15, OpExecutionMode = 16,
  OpCapability = 17, OpTypeVoid = 19, OpTypeBool = 20, OpTypeInt = 21, OpTypeFloat = 22, OpTypeVector = 23,
  OpTypeImage = 25, OpTypeSampler = 26, OpTypeSampledImage = 27, OpTypeArray = 28, OpTypeRuntimeArray = 29,
  OpTypeStruct = 30, OpTypePointer = 32, OpTypeFunction = 33, OpConstantTrue = 41, OpConstantFalse = 42,
  OpConstant = 43, OpConstantComposite = 44, OpConstantNull = 46, OpFunction = 54, OpFunctionEnd = 56, OpFunctionCall = 57,
  OpVariable = 59, OpLoad = 61, OpStore = 62, OpAccessChain = 65, OpInBoundsAccessChain = 66, OpDecorate = 71,
  OpMemberDecorate = 72, OpDecorationGroup = 73, OpGroupDecorate = 74, OpGroupMemberDecorate = 75,
  OpVectorShuffle = 79, OpCompositeConstruct = 80, OpCompositeExtract = 81, OpCompositeInsert = 82, OpCopyObject = 83,
  OpSampledImage = 86, OpImageSampleImplicitLod = 87, OpImageSampleExplicitLod = 88, OpImageSampleProjImplicitLod = 91,
  OpImageSampleProjExplicitLod = 92, OpImageFetch = 95, OpImageGather = 96, OpImageQuerySizeLod = 103,
  OpImageQueryLod = 105,
  OpConvertFToU = 109, OpConvertFToS = 110, OpConvertSToF = 111, OpConvertUToF = 112, OpBitcast = 124, OpFNegate = 127,
  OpIAdd = 128, OpFAdd = 129, OpISub = 130, OpFSub = 131, OpIMul = 132, OpFMul = 133, OpUDiv = 134, OpFDiv = 136,
  OpUMod = 137, OpVectorTimesScalar = 142, OpDot = 148, OpAny = 154, OpAll = 155, OpIsNan = 156, OpLogicalOr = 166,
  OpLogicalAnd = 167, OpLogicalNot = 168, OpSelect = 169, OpIEqual = 170, OpINotEqual = 171, OpUGreaterThan = 172,
  OpUGreaterThanEqual = 174, OpULessThan = 176, OpSLessThan = 177, OpFOrdEqual = 180, OpFOrdNotEqual = 182,
  OpFUnordNotEqual = 183, OpFOrdLessThan = 184, OpFOrdGreaterThan = 186, OpFOrdLessThanEqual = 188,
  OpFOrdGreaterThanEqual = 190, OpShiftRightLogical = 194, OpShiftLeftLogical = 196, OpBitwiseOr = 197,
  OpBitwiseXor = 198, OpBitwiseAnd = 199, OpNot = 200, OpBitFieldInsert = 201, OpBitFieldSExtract = 202,
  OpBitFieldUExtract = 203, OpDPdxFine = 210, OpDPdyFine = 211, OpDPdxCoarse = 213, OpDPdyCoarse = 214, OpPhi = 245,
  OpLoopMerge = 246, OpSelectionMerge = 247, OpLabel = 248, OpBranch = 249, OpBranchConditional = 250, OpSwitch = 251,
  OpKill = 252, OpReturn = 253, OpUnreachable = 255, OpModuleProcessed = 330, OpExecutionModeId = 331,
  OpDecorateId = 332, OpDecorateString = 5632, OpMemberDecorateString = 5633,
};

enum Decoration : uint32_t {
  kBlock = 2, kBufferBlock = 3, kArrayStride = 6, kBuiltIn = 11, kFlat = 14, kCentroid = 16, kInvariant = 18,
  kRestrict = 19, kNonWritable = 24, kLocation = 30, kBinding = 33, kDescriptorSet = 34, kOffset = 35,
  kFastMathMode = 40, kNoContraction = 42,
};
enum StorageClass : uint32_t {
  kUniformConstant = 0, kInput = 1, kUniform = 2, kOutput = 3, kPrivate = 6, kFunction = 7, kStorageBuffer = 12,
};
enum Capability : uint32_t {
  kCapabilityShader = 1, kCapabilityClipDistance = 32, kCapabilitySampleRateShading = 35, kCapabilityImageQuery = 50,
  kCapabilityDerivativeControl = 51, kCapabilitySignedZeroInfNanPreserve = 4466, kCapabilityFloatControls2 = 6029,
};
enum ExecutionMode : uint32_t {
  kOriginUpperLeft = 7, kEarlyFragmentTests = 9, kDepthReplacing = 12, kDepthLess = 15,
  kSignedZeroInfNanPreserve = 4461, kFastMathDefault = 6028,
};
// What a driver may do with a float operation (SPV_KHR_float_controls2): lose the sign of a zero, fuse it with another,
// put sums and products in another order, and every other change that follows from these.
enum FastMath : uint32_t {
  kFastNothing = 0, kFastNoSignedZero = 4,
};
enum BuiltIn : uint32_t {
  kBuiltInPosition = 0, kBuiltInClipDistance = 3, kBuiltInFragCoord = 15, kBuiltInFrontFacing = 17,
  kBuiltInSampleId = 18, kBuiltInFragDepth = 22, kBuiltInVertexIndex = 42,
};
enum Dim : uint32_t { kDim2D = 1, kDim3D = 2, kDimCube = 3 };
enum ImageOperands : uint32_t { kImageBias = 1, kImageLod = 2, kImageGrad = 4 };
inline constexpr uint32_t kExecutionModelVertex = 0;
inline constexpr uint32_t kExecutionModelFragment = 4;
inline constexpr uint32_t kSelectionNone = 0, kSelectionDontFlatten = 2, kLoopDontUnroll = 2;
// GLSL.std.450.
enum Glsl : uint32_t {
  kRoundEven = 2, kTrunc = 3, kFAbs = 4, kFloor = 8, kFract = 10, kSin = 13, kCos = 14, kPow = 26, kExp2 = 29,
  kLog2 = 30, kSqrt = 31, kInverseSqrt = 32, kFMin = 37, kUMin = 38, kSMin = 39, kFMax = 40, kUMax = 41, kSMax = 42,
  kFClamp = 43, kUClamp = 44, kSClamp = 45, kFMix = 46, kStep = 48, kFma = 50, kLdexp = 53, kPackHalf2x16 = 58, kUnpackHalf2x16 = 62,
  kFindUMsb = 75, kNMin = 79, kNMax = 80, kNClamp = 81,
};

// One instruction in a module's words. operand(0) is the word after the opcode.
struct Instruction {
  const uint32_t* words = nullptr;
  uint32_t count = 0;  // words with the first
  size_t at = 0;       // the place of the first in the module

  uint32_t op() const { return words[0] & 0xFFFF; }
  uint32_t operands() const { return count - 1; }
  uint32_t operand(uint32_t n) const { return words[1 + n]; }
  // The literal string that starts at an operand, up to its nul.
  std::string string(uint32_t n) const {
    std::string text;
    for (uint32_t i = 0; i < (operands() - n) * 4; ++i) {
      const char c = char((operand(n + i / 4) >> (8 * (i % 4))) & 0xFF);
      if (!c) break;
      text += c;
    }
    return text;
  }
};

// Calls `each(const Instruction&)` for every instruction in order. False for a module whose words are not whole.
template <typename Each>
bool ForEach(const uint32_t* words, size_t word_count, Each each) {
  if (word_count < kHeaderWords) return false;
  for (size_t at = kHeaderWords; at < word_count;) {
    const uint32_t count = words[at] >> 16;
    if (!count || at + count > word_count) return false;
    each(Instruction{words + at, count, at});
    at += count;
  }
  return true;
}

// A stretch of instructions being written.
class Writer {
 public:
  std::vector<uint32_t> words;

  void add(uint32_t op, std::initializer_list<uint32_t> operands) {
    words.push_back(uint32_t(operands.size() + 1) << 16 | op);
    words.insert(words.end(), operands);
  }
  void copy(const Instruction& i) { words.insert(words.end(), i.words, i.words + i.count); }
  // The instruction with other words in the places given (0 is the word after the opcode).
  void copy_with(const Instruction& i, std::initializer_list<std::pair<uint32_t, uint32_t>> changed) {
    const size_t at = words.size();
    copy(i);
    for (const auto& [n, value] : changed) words[at + 1 + n] = value;
  }
  void name(uint32_t id, std::string_view text) {
    const uint32_t string_words = uint32_t(text.size() / 4 + 1);  // with its nul, whole words
    words.push_back((2 + string_words) << 16 | OpName);
    words.push_back(id);
    const size_t at = words.size();
    words.resize(at + string_words, 0);
    for (size_t i = 0; i < text.size(); ++i) words[at + i / 4] |= uint32_t(uint8_t(text[i])) << (8 * (i % 4));
  }
};

}  // namespace bf_shaders::spirv
