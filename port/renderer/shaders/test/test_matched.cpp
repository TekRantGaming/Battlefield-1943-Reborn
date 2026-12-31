// The pixel shaders that know their textures (matched.h), for every pixel shader of a prepared set, and for the snow
// and the grass made of them (variants.h): with facts drawn at random the module is the one it was made from, but that
// each word the facts are about is a constant of the right value and nothing asks for one any more. For a draw of small
// numbers without soft shadows everything but the tests for a factor of 0 is the same again, and with numbers drawn at
// random each test that is left chooses what the whole one does. Built and run by
// run.py.
//
//   test_matched <prepared set> [<folder for the modules, for spirv-val>]
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <random>
#include <string>
#include <vector>

#include "../matched.h"
#include "../prepared_set.h"
#include "../spirv_module.h"
#include "../variants.h"
#include "module_folder.h"

using namespace bf_shaders;
using namespace bf_shaders::spirv;

namespace {

unsigned long long g_checks = 0, g_failures = 0;

void expect(bool good, const char* what, const TranslationKey& key) {
  ++g_checks;
  if (good || ++g_failures > 10) return;
  std::printf("FAIL shader %016llX modification %016llX: %s\n", (unsigned long long)key.hash,
              (unsigned long long)key.modification, what);
}

// What the constants would hold for textures with these facts, and rubbish everywhere else.
struct Constants {
  uint32_t flags, scaled, signs[8], swizzles[16], color_bias[4], fetch[32 * 6];
};

// Every word of `constants` that the module loads, by the id of the loaded value.
std::map<uint32_t, uint32_t> loaded(const std::vector<uint32_t>& module, const Constants& constants) {
  std::map<uint32_t, uint32_t> values, numbers, chains;
  uint32_t system = 0, fetch = 0;
  ForEach(module.data(), module.size(), [&](const Instruction& i) {
    if (i.op() == OpName && i.string(1) == "xe_uniform_system_constants") system = i.operand(0);
    if (i.op() == OpName && i.string(1) == "xe_uniform_fetch_constants") fetch = i.operand(0);
    if (i.op() == OpConstant && i.count == 4) numbers[i.operand(1)] = i.operand(2);
    if (i.op() == OpAccessChain && (i.operand(2) == system || i.operand(2) == fetch)) {
      uint32_t at[3] = {};
      for (uint32_t n = 0; n < 3 && 3 + n < i.operands(); ++n) at[n] = numbers[i.operand(3 + n)];
      if (i.operand(2) == fetch) {
        const uint32_t word = 4 * at[1] + at[2];
        if (word % 6 == 3 || word % 6 == 4) chains[i.operand(1)] = constants.fetch[word];
      } else if (at[0] == 0) {
        chains[i.operand(1)] = constants.flags;
      } else if (at[0] == 23) {
        chains[i.operand(1)] = constants.color_bias[at[1]];
      } else if (at[0] == 16) {
        chains[i.operand(1)] = constants.scaled;
      } else if (at[0] == 17) {
        chains[i.operand(1)] = constants.signs[4 * at[1] + at[2]];
      } else if (at[0] == 18) {
        chains[i.operand(1)] = constants.swizzles[4 * at[1] + at[2]];
      }
    }
    if (i.op() == OpLoad && chains.count(i.operand(2))) values[i.operand(1)] = chains[i.operand(2)];
  });
  return values;
}

// What reads a value, as the bits it takes: of a loaded word, or of the constant in its place.
uint32_t bits_read(const std::vector<uint32_t>& module, uint32_t id) {
  std::map<uint32_t, uint32_t> numbers;
  std::map<uint32_t, bool> same{{id, true}};
  uint32_t bits = 0;
  ForEach(module.data(), module.size(), [&](const Instruction& i) {
    if (i.op() == OpConstant && i.count == 4) numbers[i.operand(1)] = i.operand(2);
    if (i.op() == OpFOrdLessThan && same.count(i.operand(2))) bits = ~0u;  // a color's scale, which is a number
    if (i.op() == OpBitcast && same.count(i.operand(2))) same[i.operand(1)] = true;
    if (i.op() == OpBitwiseAnd) {
      if (same.count(i.operand(2))) bits |= numbers[i.operand(3)];
      if (same.count(i.operand(3))) bits |= numbers[i.operand(2)];
    }
    if ((i.op() == OpBitFieldUExtract || i.op() == OpBitFieldSExtract) && same.count(i.operand(2))) {
      bits |= uint32_t(((uint64_t(1) << numbers[i.operand(4)]) - 1) << numbers[i.operand(3)]);
    }
  });
  return bits;
}

std::mt19937 g_random(1943);
unsigned g_small = 0, g_plain = 0, g_no_shadows = 0, g_needed = 0, g_numbers = 0;

// The tests for a factor of 0 in a module, run here. `sizes`: what the ids of the two factors' sizes are.
struct Row {
  float v[4] = {};
};
struct Marked {
  std::string digits;
  uint32_t a = 0, b = 0, smaller = 0, equal = 0, select = 0;
};
// Those of a module as the translator made it, by the id of the chosen product.
std::map<uint32_t, Marked> marked(const std::vector<uint32_t>& module) {
  std::map<uint32_t, Marked> by_smaller, out;
  std::map<uint32_t, uint32_t> equal;
  ForEach(module.data(), module.size(), [&](const Instruction& i) {
    if (i.op() == OpName && i.string(1)[0] == '?') by_smaller[i.operand(0)].digits = i.string(1).substr(1);
    if (i.op() == OpExtInst && by_smaller.count(i.operand(1))) {
      Marked& m = by_smaller[i.operand(1)];
      m.smaller = i.operand(1), m.a = i.operand(4), m.b = i.operand(5);
      if (i.operand(3) != kNMin) m.digits.clear();
    }
    if (i.op() == OpFOrdEqual && by_smaller.count(i.operand(2))) equal[i.operand(1)] = i.operand(2);
    if (i.op() == OpSelect && equal.count(i.operand(2))) {
      Marked m = by_smaller[equal[i.operand(2)]];
      m.equal = i.operand(2), m.select = i.operand(1);
      out[m.select] = m;
    }
  });
  return out;
}
// Of each marked product of `before`, whether `module` takes 0 for it, by component: true for sizes `rows`.
std::map<uint32_t, std::vector<bool>> chosen(const std::vector<uint32_t>& module, uint32_t old_bound,
                                             const std::map<uint32_t, Marked>& before, std::map<uint32_t, Row> rows) {
  std::map<uint32_t, uint32_t> parts;  // the ids of the tests of the module before
  for (const auto& [id, m] : before) parts[m.smaller] = parts[m.equal] = parts[id] = id;
  std::map<uint32_t, std::vector<bool>> out;
  ForEach(module.data(), module.size(), [&](const Instruction& i) {
    if (i.op() == OpConstantNull) rows[i.operand(1)] = {};
    if (i.count < 4 || (!parts.count(i.operand(1)) && i.operand(1) < old_bound)) return;
    const uint32_t id = i.operand(1);
    if (i.op() == OpExtInst) {
      for (int c = 0; c < 4; ++c) rows[id].v[c] = std::fmin(rows[i.operand(4)].v[c], rows[i.operand(5)].v[c]);
    } else if (i.op() == OpFOrdEqual) {
      const Row from = rows[i.operand(2)];
      for (int c = 0; c < 4; ++c) rows[id].v[c] = from.v[c] == 0;
    } else if (i.op() == OpVectorShuffle) {
      const uint32_t n = i.operands() - 4;  // both rows have as many components as the result
      const Row a = rows[i.operand(2)], b = rows[i.operand(3)];
      for (uint32_t c = 0; c < n; ++c) {
        const uint32_t from = i.operand(4 + c);
        rows[id].v[c] = from < n ? a.v[from] : b.v[from - n];
      }
    } else if (i.op() == OpSelect) {
      for (int c = 0; c < 4; ++c) out[id].push_back(rows[i.operand(2)].v[c] != 0);
    } else if (i.op() == OpCopyObject) {
      out[id].assign(4, false);
    }
  });
  return out;
}

unsigned g_made = 0, g_without = 0, g_known = 0, g_biased = 0;

// What a draw of small numbers without soft shadows draws with, beside `module`, which knows everything else.
std::vector<uint32_t> g_last;  // for spirv-val
void check_small(const std::vector<uint32_t>& module, const std::vector<uint32_t>& words, uint32_t textures,
                 const TextureFact* facts, PixelState state, const TranslationKey& key) {
  std::vector<uint8_t> reads;
  const uint32_t asked = DrawFactsAsked(words.data(), words.size(), &reads);
  state.flags |= PixelState::kSmallNumbers | PixelState::kNoSoftShadows;
  Matching matching;
  const std::vector<uint32_t> small =
      MakeMatchedPixelShader(words.data(), words.size(), textures, facts, &state, &matching);
  g_last = small;
  const std::map<uint32_t, Marked> before = marked(words);
  expect(((asked & PixelState::kSmallNumbers) != 0) == !before.empty(), "it says whether it has such products", key);
  expect(matching.plain == before.size() && before.size() == marked(module).size(), "every one is found", key);
  expect(marked(small).size() <= before.size(), "some may still have a part of a test", key);
  if (asked) expect(small != module, "it changes something", key);
  else expect(small == module, "it changes nothing", key);
  uint32_t constants = 0, needed = 0;
  spirv::ForEach(words.data(), words.size(), [&](const spirv::Instruction& i) {
    if (i.op() == spirv::OpName && i.string(1)[0] == '!') constants = uint32_t(i.string(1).size() - 1);
  });
  for (const uint8_t r : reads) needed += uint32_t(std::popcount(r));
  expect(reads.size() == (constants + 7) / 8 * 8, "each constant has its digit, and room behind them", key);
  g_needed += needed, g_numbers += 4 * constants;
  g_small += !before.empty(), g_no_shadows += (asked & PixelState::kNoSoftShadows) != 0;
  const uint32_t bound = words[kBoundWord];

  // Numbers at random: with a finite first factor where the digit's bit 0 says so, and a second one where bit 1 does.
  static constexpr float kFinite[] = {0.0f, 0.0f, 1.0f, 3e4f, 1e-30f};
  const float any[] = {0.0f, 0.0f, 1.0f, 1e30f, std::numeric_limits<float>::infinity(),
                       std::numeric_limits<float>::quiet_NaN()};
  bool same = true, digits = true;
  for (int turn = 0; turn < 8 && !before.empty(); ++turn) {
    std::map<uint32_t, Row> rows;
    std::map<uint32_t, std::pair<Row, Row>> factors;
    for (const auto& [id, m] : before) {
      digits &= !m.digits.empty() && m.digits.size() <= 4 && m.digits.find_first_not_of("0123") == std::string::npos &&
                m.digits.find_first_not_of('0') != std::string::npos;
      // A size that two products share is as finite as either of them needs.
      for (uint32_t c = 0; c < m.digits.size(); ++c) {
        for (uint32_t k = 0; k < 2; ++k) {
          const uint32_t id_of = k ? m.b : m.a;
          float& to = rows[id_of].v[c];
          const bool finite = (m.digits[c] - '0') >> k & 1;
          const bool first = !factors.count(id_of) || factors[id_of].second.v[c] == 0;
          if (first || (finite && !std::isfinite(to))) {
            to = finite ? kFinite[g_random() % std::size(kFinite)] : any[g_random() % std::size(any)];
          }
          factors[id_of].second.v[c] = 1;
        }
      }
    }
    const auto whole = chosen(module, bound, before, rows), shorter = chosen(small, bound, before, rows);
    same &= whole.size() == before.size() && shorter.size() == before.size();
    for (const auto& [id, m] : before) {
      if (!same) break;
      for (uint32_t c = 0; c < m.digits.size(); ++c) {
        const float product = rows[m.a].v[c] * rows[m.b].v[c];
        const float one = whole.at(id)[c] ? 0.0f : product, other = shorter.at(id)[c] ? 0.0f : product;
        same &= std::isnan(one) ? std::isnan(other) : one == other;
      }
    }
  }
  expect(digits, "a digit for each component, and one of them not 0", key);
  expect(same, "each shorter test chooses what the whole one does", key);
  g_plain += unsigned(before.size());

  // And everything else is the same.
  std::vector<uint32_t> left, right;
  std::map<uint32_t, bool> parts, nulls;
  for (const auto& [id, m] : before) parts[m.smaller] = parts[m.equal] = parts[id] = true;
  ForEach(small.data(), small.size(), [&](const Instruction& i) {
    if (i.op() == OpConstantNull) nulls[i.operand(1)] = true;
  });
  const auto rest = [&](const std::vector<uint32_t>& of, std::vector<uint32_t>& to) {
    ForEach(of.data(), of.size(), [&](const Instruction& i) {
      if (i.op() == OpName && parts.count(i.operand(0))) return;
      if (i.op() == OpConstantNull) return;
      if (i.op() == OpLoad && nulls.count(i.operand(1))) return;
      const bool of_test = i.op() == OpExtInst || i.op() == OpFOrdEqual || i.op() == OpSelect || i.op() == OpCopyObject ||
                           i.op() == OpVectorShuffle;
      if (of_test && (parts.count(i.operand(1)) || i.operand(1) >= bound)) return;
      to.insert(to.end(), i.words, i.words + i.count);
    });
  };
  rest(module, left);
  rest(small, right);
  expect(left == right, "everything but the tests is as it was", key);
}

// One shader, `words`, which is `what` made of the translation `key`. The module goes into `folder` for spirv-val.
void check(const std::vector<uint32_t>& words, const TranslationKey& key, const char* what,
           const std::filesystem::path& folder) {
  uint32_t textures = 0;
  ForEach(words.data(), words.size(), [&](const Instruction& i) {
    if (i.op() != OpName) return;
    const std::string name = i.string(1);
    if (name.compare(0, 10, "xe_texture") == 0) textures |= 1u << (std::atoi(name.c_str() + 10) & 31);
  });

  Constants constants;
  for (uint32_t* w = &constants.flags; w < constants.fetch + 32 * 6; ++w) *w = uint32_t(g_random());
  PixelState state;
  state.flags = constants.flags & ~(PixelState::kSmallNumbers | PixelState::kNoSoftShadows);
  std::memcpy(state.color_exp_bias, constants.color_bias, sizeof(state.color_exp_bias));
  TextureFact facts[32];
  uint32_t count = 0, with_bias = 0;
  for (uint32_t left = textures; left; left &= left - 1) {
    const uint32_t c = uint32_t(std::countr_zero(left));
    uint32_t& word_4 = constants.fetch[6 * c + 4];
    if (g_random() % 4) word_4 &= ~(0x3FFu << 12);
    if (word_4 >> 12 & 0x3FF) with_bias |= 1u << c;
    facts[count++] = MakeTextureFact(constants.swizzles[c >> 1] >> 12 * (c & 1), constants.signs[c >> 2] >> 8 * (c & 3),
                                     constants.fetch[6 * c + 3], word_4, constants.scaled >> c & 1);
  }
  Matching matching;
  const std::vector<uint32_t> module =
      MakeMatchedPixelShader(words.data(), words.size(), textures, facts, &state, &matching);
  if (!textures) {
    ++g_without;
    expect(MakeMatchedPixelShader(words.data(), words.size(), 0, facts, nullptr).empty(), "nothing is known", key);
  }
  expect(!module.empty(), "a shader knows something", key);
  if (module.empty()) return;
  ++g_made;
  g_known += matching.known;
  expect(module == MakeMatchedPixelShader(words.data(), words.size(), textures, facts, &state), "the same twice", key);

  // Each load is gone, or it is that of a word with a bias.
  const std::map<uint32_t, uint32_t> before = loaded(words, constants), after = loaded(module, constants);
  expect(matching.asked == 0, "every use is of bits that are known", key);
  expect(before.size() == after.size() + matching.known, "as many loads went as it says", key);
  if (with_bias) g_biased += unsigned(after.size());
  expect(with_bias || after.empty(), "no load is left where no texture has a bias", key);

  // The rest is word for word the same: without the loads there, and without the constants here.
  std::vector<uint32_t> left, right;
  bool constants_right = true;
  std::map<uint32_t, uint32_t> put;
  ForEach(words.data(), words.size(), [&](const Instruction& i) {
    if (i.op() == OpLoad && before.count(i.operand(1)) && !after.count(i.operand(1))) return;
    left.insert(left.end(), i.words, i.words + i.count);
  });
  ForEach(module.data(), module.size(), [&](const Instruction& i) {
    if (i.op() == OpConstant && i.count == 4 && before.count(i.operand(1))) {
      put[i.operand(1)] = i.operand(2);
      return;
    }
    right.insert(right.end(), i.words, i.words + i.count);
  });
  expect(left == right, "everything else is as it was", key);
  for (const auto& [id, value] : put) {
    constants_right &= !((value ^ before.at(id)) & bits_read(module, id)) && bits_read(module, id);
  }
  expect(constants_right && put.size() == matching.known, "each constant has the bits that are read of the word", key);

  check_small(module, words, textures, facts, state, key);

  if (folder.empty()) return;
  char file[96];
  std::snprintf(file, sizeof(file), "%s_%016llX_%016llX.spv", what, (unsigned long long)key.hash,
                (unsigned long long)key.modification);
  bf_shaders::test::put_module(folder, file, module);
  if (g_last == module) return;
  std::snprintf(file, sizeof(file), "%s_%016llX_%016llX_small.spv", what, (unsigned long long)key.hash,
                (unsigned long long)key.modification);
  bf_shaders::test::put_module(folder, file, g_last);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) return 2;
  PreparedSet set;
  std::string error;
  if (!set.Read(argv[1], &error)) {
    std::printf("%s\n", error.c_str());
    return 1;
  }
  std::filesystem::path folder;
  if (argc > 2) std::filesystem::create_directories(folder = argv[2]);

  unsigned variants = 0;
  for (const auto& [key, spirv] : set.records()) {
    if (key.type == uint8_t(ShaderType::kVertex)) continue;
    std::vector<uint32_t> words(spirv.size() / 4);
    std::memcpy(words.data(), spirv.data(), words.size() * 4);
    check(words, key, "matched", folder);
    if (const std::vector<uint32_t> snow = MakeSnowPixelShader(words.data(), words.size()); !snow.empty()) {
      check(snow, key, "snow", folder);
      ++variants;
    }
    if (const std::vector<uint32_t> water = MakeWaterPixelShader(words.data(), words.size(), 1); !water.empty()) {
      check(water, key, "water", folder);
      ++variants;
    }
    for (uint32_t fetch = 0; fetch < 32; ++fetch) {
      const std::vector<uint32_t> tint = MakeTintPixelShader(words.data(), words.size(), fetch);
      if (tint.empty()) continue;
      check(tint, key, "tint", folder);
      ++variants;
      break;
    }
  }
  // The shaders with the card's own slopes and the shorter ways, as the game has them. test_zero_sign wrote them.
  unsigned short_ones = 0;
  for (const auto& entry : std::filesystem::directory_iterator(argc > 3 ? argv[3] : ".")) {
    const std::string name = entry.path().filename().string();
    unsigned long long hash = 0, modification = 0;
    if (argc < 4 || std::sscanf(name.c_str(), "short_ps_%llx_%llx.spv", &hash, &modification) != 2) continue;
    std::vector<uint32_t> words(size_t(entry.file_size()) / 4);
    std::ifstream(entry.path(), std::ios::binary)
        .read(reinterpret_cast<char*>(words.data()), std::streamsize(words.size() * 4));
    TranslationKey key;
    key.type = uint8_t(ShaderType::kPixel), key.hash = hash, key.modification = modification;
    check(words, key, "short", folder);
    ++short_ones;
  }
  if (argc > 3) std::printf("%u of them as the game has them\n", short_ones);
  if (argc > 3 && !short_ones) ++g_failures;
  std::printf("matched pixel shaders: %u made, %u of them of snow or grass, %u without textures; %u words known, %u "
              "asked for because of a bias\n", g_made, variants, g_without, g_known, g_biased);
  std::printf("of small numbers: %u shaders with %u products whose test goes or is shorter; %u without the soft shadows\n",
              g_small, g_plain, g_no_shadows);
  std::printf("test_matched: of the %u numbers in their constants %u have to be small\n", g_numbers, g_needed);
  if (!folder.empty()) bf_shaders::test::say_modules();
  std::printf("test_matched: %llu checks, %llu failures\n", g_checks, g_failures);
  return g_failures || !g_made ? 1 : 0;
}
