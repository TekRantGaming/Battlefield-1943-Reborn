// A pixel shader that knows its textures: see matched.h.
#include "matched.h"

#include <bit>
#include <map>
#include <unordered_map>
#include <utility>

#include "spirv_module.h"

namespace bf_shaders {

namespace {

using namespace spirv;

// The members of the system constants that say what the textures are (translate/translation.h, kSystemConstants), and
// the words of a fetch constant that do.
constexpr uint32_t kMemberFlags = 0, kMemberScaled = 16, kMemberSigns = 17, kMemberSwizzles = 18, kMemberColorBias = 23,
                   kMemberSoftShadow = 36;
constexpr uint32_t kWordExponent = 3, kWordBias = 4;

// A word of the constants: its value as far as the facts say it. Or a row of four that is 0.
struct Word {
  uint32_t known = 0;  // the bits that are
  uint32_t value = 0;
  bool row = false;
};

class Facts {
 public:
  Facts(uint32_t textures, const TextureFact* facts, const PixelState* state) {
    if (state) {
      set(flags, PixelState::kFlags, state->flags & PixelState::kFlags);
      if (state->flags & PixelState::kNoSoftShadows) soft_shadow = {~0u, 0, true};
      for (uint32_t i = 0; i < 4; ++i) set(color_bias[i], ~0u, state->color_exp_bias[i]);
    }
    for (uint32_t left = textures; left; left &= left - 1) {
      const uint32_t c = uint32_t(std::countr_zero(left));
      const TextureFact f = *facts++;
      set(scaled, 1u << c, (f >> 29 & 1) << c);
      set(signs[c >> 2], 0xFFu << 8 * (c & 3), (f >> 12 & 0xFF) << 8 * (c & 3));
      set(swizzles[c >> 1], 0xFFFu << 12 * (c & 1), (f & 0xFFF) << 12 * (c & 1));
      set(exponent[c], 0x3Fu << 13, (f >> 20 & 0x3F) << 13);
      if (f >> 26 & 1) set(bias[c], 0x3FFu << 12 | 3, f >> 27 & 3);
    }
  }
  // The word that an access chain names by its constant indices, null for one the facts say nothing of.
  const Word* system(uint32_t indices, const uint32_t (&at)[3]) const {
    if (indices == 1) return at[0] == kMemberFlags ? found(flags) : at[0] == kMemberScaled ? found(scaled) : nullptr;
    if (indices == 2 && at[0] == kMemberSoftShadow) return !at[1] ? found(soft_shadow) : nullptr;
    if (indices == 2) return at[0] == kMemberColorBias && at[1] < 4 ? found(color_bias[at[1]]) : nullptr;
    if (at[0] == kMemberSigns && at[1] < 2 && at[2] < 4) return found(signs[4 * at[1] + at[2]]);
    if (at[0] == kMemberSwizzles && at[1] < 4 && at[2] < 4) return found(swizzles[4 * at[1] + at[2]]);
    return nullptr;
  }
  const Word* fetch(uint32_t word) const {
    if (word >= 32 * 6) return nullptr;
    if (word % 6 == kWordExponent) return found(exponent[word / 6]);
    return word % 6 == kWordBias ? found(bias[word / 6]) : nullptr;
  }

 private:
  static void set(Word& word, uint32_t bits, uint32_t value) {
    word.known |= bits;
    word.value |= value;
  }
  static const Word* found(const Word& word) { return word.known ? &word : nullptr; }

  Word flags, soft_shadow, scaled, signs[8], swizzles[16], color_bias[4], exponent[32], bias[32];
};

// The tests for a factor of 0 that have a name (TestMark), in a module for a draw of small numbers. Each is the smaller
// of the two factors' sizes, compared with 0, and that chooses between 0 and the product. Written again it asks only
// for what can be: of a component with two finite factors nothing, and with one finite factor whether that is 0.
class Tests {
 public:
  bool empty() const { return compared_.empty(); }
  uint32_t count() const { return uint32_t(compared_.size()); }

  void name(uint32_t id, std::string finite) { tests_[id].finite = std::move(finite); }
  // The instructions of a function, in their order.
  void read(const Instruction& i) {
    if (i.op() == OpExtInst && i.count == 7) {
      const auto at = tests_.find(i.operand(1));
      if (at == tests_.end()) return;
      at->second.type = i.operand(0);
      at->second.factors[0] = i.operand(4), at->second.factors[1] = i.operand(5);
    } else if (i.op() == OpFOrdEqual) {
      const auto at = tests_.find(i.operand(2));
      if (at == tests_.end()) return;
      compared_[i.operand(1)] = &at->second;
      if (at->second.has('3') && !at->second.none()) falses_.try_emplace(i.operand(0), 0);
    }
  }

  // Before the first function. `bound`: the module's next free id.
  void declare(Writer& out, uint32_t& bound) {
    for (auto& [type, id] : falses_) out.add(OpConstantNull, {type, id = bound++});
  }
  // Writes what comes in the place of an instruction. False when that stays as it is.
  bool write(const Instruction& i, Writer& out, uint32_t& bound) const {
    if (i.op() == OpName || i.op() == OpExtInst) {
      const auto at = tests_.find(i.operand(i.op() == OpName ? 0 : 1));
      return at != tests_.end() && !at->second.has('0');
    }
    if (i.op() == OpFOrdEqual) {
      const auto at = compared_.find(i.operand(1));
      if (at == compared_.end()) return false;
      if (!at->second->none()) compare(i, *at->second, out, bound);
      return true;
    }
    if (i.op() == OpSelect) {
      const auto at = compared_.find(i.operand(2));
      if (at == compared_.end() || !at->second->none()) return false;
      out.add(OpCopyObject, {i.operand(0), i.operand(1), i.operand(4)});
      return true;
    }
    return false;
  }

 private:
  struct Test {
    std::string finite;                  // the name's digits, one for each component
    uint32_t type = 0, factors[2] = {};  // the two sizes, and what they are
    bool has(char digit) const { return finite.find(digit) != std::string::npos; }
    bool none() const { return finite.find_first_not_of('3') == std::string::npos; }
  };

  // `i` is the comparison of the smaller factors with 0.
  void compare(const Instruction& i, const Test& test, Writer& out, uint32_t& bound) const {
    const uint32_t count = uint32_t(test.finite.size());
    // The components of `a`, but of `b` those with this digit.
    const auto either = [&](uint32_t type, uint32_t id, uint32_t a, uint32_t b, char digit) {
      out.words.insert(out.words.end(), {(5 + count) << 16 | OpVectorShuffle, type, id, a, b});
      for (uint32_t c = 0; c < count; ++c) out.words.push_back(test.finite[c] == digit ? count + c : c);
      return id;
    };
    uint32_t value = i.operand(2);
    if (count == 1) {
      value = test.factors[test.has('2')];
    } else if (test.has('1') || test.has('2')) {
      value = either(test.type, bound++, test.factors[0], test.factors[1], '2');
      if (test.has('0')) value = either(test.type, bound++, value, i.operand(2), '0');
    }
    if (!test.has('3')) {
      out.copy_with(i, {{2, value}});
      return;
    }
    const uint32_t equal = bound++;
    out.copy_with(i, {{1, equal}, {2, value}});
    either(i.operand(0), i.operand(1), equal, falses_.at(i.operand(0)), '3');
  }

  std::unordered_map<uint32_t, Test> tests_;             // by the id of the smaller factors
  std::unordered_map<uint32_t, const Test*> compared_;   // by that of the comparison
  std::map<uint32_t, uint32_t> falses_;                  // a row of false for each type of a comparison that needs one
};

}  // namespace

uint32_t DrawFactsAsked(const uint32_t* words, size_t word_count, std::vector<uint8_t>* reads) {
  uint32_t asked = 0, system = 0;
  if (reads) reads->clear();
  std::unordered_map<uint32_t, uint32_t> constants;
  if (word_count < kHeaderWords || words[0] != kMagic) return 0;
  ForEach(words, word_count, [&](const Instruction& i) {
    if (i.op() == OpName && i.count >= 3) {
      if ((i.operand(1) & 0xFF) == '?') asked |= PixelState::kSmallNumbers;
      if ((i.operand(1) & 0xFF) == '!' && reads) {
        for (const char c : i.string(1).substr(1)) reads->push_back(uint8_t(c <= '9' ? c - '0' : c - 'a' + 10));
        reads->resize((reads->size() + 7) & ~size_t(7));
      }
      if (!system && i.string(1) == "xe_uniform_system_constants") system = i.operand(0);
    } else if (i.op() == OpConstant && i.count == 4 && (i.operand(2) == kMemberSoftShadow || !i.operand(2))) {
      constants[i.operand(1)] = i.operand(2);
    } else if (i.op() == OpAccessChain && i.count == 6 && i.operand(2) == system) {
      const auto member = constants.find(i.operand(3)), row = constants.find(i.operand(4));
      if (member != constants.end() && member->second && row != constants.end() && !row->second) {
        asked |= PixelState::kNoSoftShadows;
      }
    }
  });
  return asked;
}

std::vector<uint32_t> MakeMatchedPixelShader(const uint32_t* words, size_t word_count, uint32_t textures,
                                             const TextureFact* facts, const PixelState* state, Matching* matching) {
  if (matching) *matching = Matching();
  if (word_count < kHeaderWords || words[0] != kMagic) return {};
  const Facts known(textures, facts, state);

  // The loads of the words that the facts are about: by the id of the value, and of what is the same value in another
  // type. `whole`: every use so far reads known bits only.
  struct Load {
    const Word* word = nullptr;
    uint32_t type = 0;
    bool whole = true;
  };
  std::unordered_map<uint32_t, Load> loads;
  std::unordered_map<uint32_t, uint32_t> same, constants;
  std::unordered_map<uint32_t, const Word*> pointers;
  const bool small = state && (state->flags & PixelState::kSmallNumbers);
  Tests tests;
  uint32_t system = 0, fetch = 0;
  size_t first_function = 0;
  auto constant = [&](uint32_t id, uint32_t& value) {
    const auto at = constants.find(id);
    if (at != constants.end()) value = at->second;
    return at != constants.end();
  };
  auto load_of = [&](uint32_t id) -> Load* {
    const auto first = same.find(id);
    const auto at = loads.find(first == same.end() ? id : first->second);
    return at == loads.end() ? nullptr : &at->second;
  };
  const bool read = ForEach(words, word_count, [&](const Instruction& i) {
    if (!first_function) {
      if (i.op() == OpFunction) first_function = i.at;
      if (i.op() == OpConstant && i.count == 4) constants[i.operand(1)] = i.operand(2);
      if (i.op() == OpName && i.count >= 3) {
        const std::string name = i.string(1);
        if (name == "xe_uniform_system_constants") system = i.operand(0);
        if (name == "xe_uniform_fetch_constants") fetch = i.operand(0);
        if (small && name[0] == '?') tests.name(i.operand(0), name.substr(1));
      }
      return;
    }
    tests.read(i);
    // What a known value goes into.
    switch (i.op()) {
      case OpAccessChain: case OpInBoundsAccessChain: {
        uint32_t at[3] = {};
        const uint32_t indices = i.count - 4;
        if ((i.operand(2) != system && i.operand(2) != fetch) || !i.operand(2) || !indices || indices > 3) return;
        for (uint32_t n = 0; n < indices; ++n) {
          if (!constant(i.operand(3 + n), at[n])) return;
        }
        const Word* word = nullptr;
        if (i.operand(2) == system) {
          word = known.system(indices, at);
        } else if (indices == 3 && !at[0] && at[2] < 4) {
          word = known.fetch(4 * at[1] + at[2]);
        }
        if (word) pointers[i.operand(1)] = word;
        return;
      }
      case OpLoad:
        if (const auto at = pointers.find(i.operand(2)); at != pointers.end()) {
          loads[i.operand(1)] = {at->second, i.operand(0), true};
          return;
        }
        break;
      case OpBitcast:
        if (load_of(i.operand(2))) {
          const auto first = same.find(i.operand(2));
          same[i.operand(1)] = first == same.end() ? i.operand(2) : first->second;
          return;
        }
        break;
      case OpBitFieldUExtract: case OpBitFieldSExtract: {
        uint32_t offset = 0, count = 0;
        Load* const load = load_of(i.operand(2));
        if (!load || !constant(i.operand(3), offset) || !constant(i.operand(4), count)) break;
        const uint64_t bits = ((uint64_t(1) << (count & 63)) - 1) << (offset & 31);
        if (offset + count > 32 || (bits & ~uint64_t(load->word->known))) load->whole = false;
        return;
      }
      case OpBitwiseAnd: {
        uint32_t mask = 0;
        const bool second = constant(i.operand(3), mask);
        Load* const load = load_of(i.operand(second ? 2 : 3));
        if (!load || (!second && !constant(i.operand(2), mask))) break;
        if (mask & ~load->word->known) load->whole = false;
        return;
      }
      default: break;
    }
    // Anything else may read all of it. A number in the place of an id, a component's say, only keeps a load.
    for (uint32_t n = 0; n < i.operands(); ++n) {
      if (n == 3 && i.op() == OpExtInst) continue;  // the operation's number
      if (Load* const load = load_of(i.operand(n))) load->whole &= load->word->known == ~0u;
    }
  });
  if (!read || !first_function) return {};

  uint32_t replaced = 0;
  for (const auto& [id, load] : loads) replaced += load.whole;
  if (matching) *matching = {replaced, uint32_t(loads.size()) - replaced, tests.count()};
  if (!replaced && tests.empty()) return {};

  Writer out;
  out.words.reserve(word_count + 4 * size_t(replaced) + 16 * size_t(tests.count()));
  out.words.assign(words, words + kHeaderWords);
  std::vector<uint32_t> declared;  // in the order of the loads, so that the module is the same every time
  ForEach(words, word_count, [&](const Instruction& i) {
    if (i.op() != OpLoad || i.at < first_function) return;
    const auto at = loads.find(i.operand(1));
    if (at != loads.end() && at->second.whole) declared.push_back(i.operand(1));
  });
  uint32_t bound = words[kBoundWord];
  ForEach(words, word_count, [&](const Instruction& i) {
    if (i.at == first_function) {
      for (const uint32_t id : declared) {
        const Load& load = loads.at(id);
        if (load.word->row) {
          out.add(OpConstantNull, {load.type, id});
        } else {
          out.add(OpConstant, {load.type, id, load.word->value});
        }
      }
      tests.declare(out, bound);
    }
    if (i.op() == OpLoad && i.at >= first_function) {
      const auto at = loads.find(i.operand(1));
      if (at != loads.end() && at->second.whole) return;
    }
    if (!tests.write(i, out, bound)) out.copy(i);
  });
  out.words[kBoundWord] = bound;
  return out.words;
}

}  // namespace bf_shaders
