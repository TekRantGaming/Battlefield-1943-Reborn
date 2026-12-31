// A pixel shader that knows its textures.
//
// A translation asks the constants of each draw what its textures are: which component stands where, which of them are
// signed, from minus one to one or in gamma, by what power of two they are scaled, the bias of the level of detail. On
// the console the texture unit did that. In a shader it is a dozen branches and selects for every sample, and most of
// what the card does for a pixel of the island (docs/r2d/core.md, "Shaders that know their textures"). The answers are
// nearly always the same for a shader, since a material's textures have the same formats wherever it is used.
//
// MakeMatchedPixelShader makes the same shader with the answers written in: each load of such a word is a constant
// under the same id, and the driver's compiler leaves out what cannot happen. Everything else stays word for word, so
// the shader gives what the translation gives as long as the draw's constants say what the facts say. Whoever draws
// with it has to see to that at every draw (../draw/src/matched_pipelines.h).
//
// Two things more that a draw can know of its numbers (PixelState):
//
// - Its constants and textures are small. On the console 0 times infinity is 0, so a translation tests each product for
//   a factor of 0. Where both factors are certainly finite the test says nothing, and where one is, only that one can
//   be the 0 that matters. Which those are the translator finds in the game's program (translate/finite.h), and with
//   ZeroProducts::kMarked it names the tests so (TestMark). A plain product may give -0 where the tested one gives 0, so
//   a test whose zero's sign something can tell has no name.
// - The soft shadows are off. A shader that filters the sun's shadow then goes without all of their code.
//
// Standard C++20 only.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace bf_shaders {

// What the constants say of one texture, in one word: bits 0 to 11 the swizzle and 12 to 19 the signs as the system
// constants have them, 20 to 25 the exponent, 26 whether the bias of the level of detail is none, 27 and 28 with it the
// filters of a volume, 29 whether it was drawn at the render scale. With a bias bits 26 to 28 are 0: the shader goes on
// asking for that word, since a constant power of two may be rounded another way than the card's.
using TextureFact = uint32_t;
constexpr TextureFact kDrawnLarger = 1u << 29;
// `word_3` and `word_4` are the fetch constant's as the draw sends them.
constexpr TextureFact MakeTextureFact(uint32_t swizzle, uint32_t signs, uint32_t word_3, uint32_t word_4,
                                      bool scaled) {
  const bool no_bias = !(word_4 >> 12 & 0x3FF);
  return (swizzle & 0xFFF) | (signs & 0xFF) << 12 | (word_3 >> 13 & 0x3F) << 20 |
         (no_bias ? 1u << 26 | (word_4 & 3) << 27 : 0) | (scaled ? kDrawnLarger : 0);
}

// What a draw of small numbers has, as powers of two: each number of the constants that its pixel shader reads (what
// ConstantsMark says of them) is below the one in size, and no texture gives a number above the other.
constexpr int kSmallConstant = 16, kSmallTexture = 10;
// Of a constant's bits, for either sign: infinity and what is no number are not below.
constexpr uint32_t kSmallConstantBits = uint32_t(127 + kSmallConstant) << 23;
// By the game's format, the console's number of it, and the exponent of a texture's fetch constant (words 1 and 3 as
// the draw sends them). The formats with infinities are the half and the whole floats, 30 to 32, 36 to 38 and 57; 33 to
// 35 are whole numbers of 32 bits. No other gives more than 32, as 16 bits as a fixed number and the ten bit floats do.
constexpr bool IsSmallTexture(uint32_t word_1, uint32_t word_3) {
  const uint32_t format = word_1 & 0x3F;
  const int exponent = int(word_3 << 13) >> 26;  // bits 13 to 18, with a sign
  return !(format >= 30 && format <= 38) && format != 57 && exponent <= kSmallTexture - 5;
}

// What the draw's state says to a pixel shader through the system constants: which alpha test there is, which targets
// take gamma, what kind of primitive it is, and by what power of two each color is scaled. A pipeline's draws nearly
// always have the same.
struct PixelState {
  static constexpr uint32_t kFlags = 3u << 11 | 0x7Fu << 16;  // of the flags, the bits a pixel shader reads
  // Beside them what is no flag of the constants: the draw's numbers are small, and the soft shadows are off (the first
  // row of their system constant is 0). Only for a shader that asks for it (DrawFactsAsked).
  static constexpr uint32_t kSmallNumbers = 1u << 24, kNoSoftShadows = 1u << 25;
  uint32_t flags = 0;
  uint32_t color_exp_bias[4] = {};  // the bits of the four floats
  bool operator==(const PixelState&) const = default;
};

// What came of it, for the tests and the log.
struct Matching {
  uint32_t known = 0;  // loads that are constants now
  uint32_t asked = 0;  // those of the same words that stayed, since something reads more of the word than is known
  uint32_t plain = 0;  // products that are tested no more, in any of their components
};
// `textures`: the fetch constants the facts are of (bit i for constant i), and `facts` one of each, in the order of the
// bits. `state`: null when it is not known. Empty when the words are no module of our translator's or nothing of it
// changes.
std::vector<uint32_t> MakeMatchedPixelShader(const uint32_t* words, size_t word_count, uint32_t textures,
                                             const TextureFact* facts, const PixelState* state,
                                             Matching* matching = nullptr);

// Which of kSmallNumbers and kNoSoftShadows would change this module of our translator's. `reads`: for each of its float
// constants the components that have to be small for the first, a bit for each. Zeros follow up to a multiple of 8.
uint32_t DrawFactsAsked(const uint32_t* words, size_t word_count, std::vector<uint8_t>* reads = nullptr);

// The name of a test for a factor of 0, the NMin of the two factors' sizes, which only the comparison with 0 behind it
// reads. For each of its components one digit, whose bit 0 says that the first factor is finite in a draw of small
// numbers, and bit 1 the same of the second.
inline std::string TestMark(const uint32_t* finite, uint32_t components) {
  std::string name = "?";
  for (uint32_t c = 0; c < components; ++c) name += char('0' + finite[c]);
  return name;
}

// The name of the type of the float constants' array, with one digit in base 16 for each constant: the components that
// the names of the tests take to be small. What the game leaves in the others may be anything.
inline std::string ConstantsMark(const std::vector<uint8_t>& reads) {
  std::string name = "!";
  for (const uint8_t r : reads) name += "0123456789abcdef"[r & 0xF];
  return name;
}

// To be raised when it makes another shader of the same words, facts and state: the driver's store has none of them.
constexpr uint64_t kMatchedRules = 2;

}  // namespace bf_shaders
