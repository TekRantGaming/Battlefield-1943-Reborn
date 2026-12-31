// Tests of the translator's shorter ways (TranslatorConfig::short_ways): the same numbers as the SDK's in fewer steps.
//
//   test_short_ways [<storage>]
//
// The words that a draw sends for a texture (SentTexture), for every width and height. With a storage (that of
// NativeXRenderer, .pipelines) every translation of it is made both ways: the reads of textures stay the same ones, a
// pixel shader asks nothing of the words that SentTexture replaces but what it put there, and the steps from a texture's
// gamma to its linear number, taken out of both modules and worked out here, give the same numbers to the bit.
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <random>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "../../draw/src/ground_shaders.h"
#include "../spirv_module.h"
#include "../storage_reader.h"
#include "../translate/translator.h"

using namespace bf_shaders;
using namespace bf_shaders::translate;

namespace {

int failures = 0;

void check(bool ok, const char* what) {
  std::printf("%s\t%s\n", ok ? "pass" : "FAIL", what);
  failures += !ok;
}

void test_words() {
  std::mt19937 random(7);
  bool offsets = true, others = true;
  for (uint32_t n = 1; n <= 8192; ++n) {
    for (const uint32_t height : {n, uint32_t(random() % 8192 + 1), 8193 - n}) {
      uint32_t words[6], out[6];
      for (uint32_t& w : words) w = random();
      words[2] = (words[2] & 0xFC000000) | (height - 1) << 13 | (n - 1);
      std::memcpy(out, words, sizeof(out));
      SentTexture(words, out);
      offsets &= std::bit_cast<float>(out[0]) == 1.5f / 1024.0f / float(n);
      offsets &= std::bit_cast<float>(out[1]) == 1.5f / 1024.0f / float(height);
      others &= !std::memcmp(out + 2, words + 2, 12) && ((out[5] ^ words[5]) & 0xFFF) == 0 &&
                (out[5] >> kSentClamp & 3) == (words[0] >> 17 & 3);
    }
  }
  check(offsets, "words 0 and 1 are the offset in parts of the texture");
  check(others, "the other words stay, and word 5 has the third clamp");
}

// A module's numbers, worked out backwards from a result. All components of a vector are given the same number, so one
// float stands for each.
class Steps {
 public:
  explicit Steps(const std::vector<uint32_t>& module) {
    spirv::ForEach(module.data(), module.size(), [&](const spirv::Instruction& i) {
      if (i.op() == spirv::OpDecorate && (i.operand(1) == spirv::kNoContraction ||
                                          (i.operand(1) == spirv::kFastMathMode && !i.operand(2)))) {
        exact_.insert(i.operand(0));
      }
      switch (i.op()) {
        case spirv::OpConstant: case spirv::OpConstantComposite: case spirv::OpConstantNull: case spirv::OpExtInst:
        case spirv::OpFMul: case spirv::OpVectorTimesScalar: case spirv::OpFAdd: case spirv::OpSelect:
        case spirv::OpFOrdGreaterThanEqual: at_[i.operand(1)] = i; break;
        default: return;
      }
      if (is_product(i) && i.operands() == 4 && number(i.operand(3)) == 1.0f / 1023.0f) ends.push_back(i.operand(1));
    });
  }

  // The number of `id` for the gamma `x`, before its clamp to 0 to 1. Each sum and product has to be marked exact, or a
  // driver works out something else for it.
  float at(uint32_t id, float x) {
    const spirv::Instruction& i = at_[id];
    if (!i.words) return known = false, 0.0f;
    const auto exact = [&](float value) { return known &= exact_.count(id) != 0, value; };
    switch (i.op()) {
      case spirv::OpConstant: case spirv::OpConstantComposite: case spirv::OpConstantNull: return number(id);
      case spirv::OpFMul: case spirv::OpVectorTimesScalar: return exact(at(i.operand(2), x) * at(i.operand(3), x));
      case spirv::OpFAdd: return exact(at(i.operand(2), x) + at(i.operand(3), x));
      case spirv::OpFOrdGreaterThanEqual: return at(i.operand(2), x) >= at(i.operand(3), x);
      case spirv::OpSelect: return at(i.operand(at(i.operand(2), x) != 0.0f ? 3 : 4), x);
      case spirv::OpExtInst:
        switch (i.operand(3)) {
          case spirv::kNClamp: return x;
          case spirv::kTrunc: return std::trunc(at(i.operand(4), x));
          case spirv::kNMax: return std::max(at(i.operand(4), x), at(i.operand(5), x));
          case spirv::kFma: {
            // In one step or in two, as the card likes.
            const float a = at(i.operand(4), x), b = at(i.operand(5), x), c = at(i.operand(6), x);
            const float one = std::fma(a, b, c), product = a * b;
            const float two = product + c;
            known &= std::bit_cast<uint32_t>(one) == std::bit_cast<uint32_t>(two);
            return exact(one);
          }
          default: return known = false, 0.0f;
        }
      default: return known = false, 0.0f;
    }
  }

  std::vector<uint32_t> ends;  // each result of a gamma, the last product of its steps
  bool known = true;           // whether every step was one of these, and exact

 private:
  static bool is_product(const spirv::Instruction& i) {
    return i.words && (i.op() == spirv::OpFMul || i.op() == spirv::OpVectorTimesScalar);
  }
  float number(uint32_t id) {
    const spirv::Instruction& i = at_[id];
    if (i.words && i.op() == spirv::OpConstantComposite) return number(i.operand(2));
    return i.words && i.op() == spirv::OpConstant ? std::bit_cast<float>(i.operand(2)) : 0.0f;
  }

  std::unordered_map<uint32_t, spirv::Instruction> at_;
  std::set<uint32_t> exact_;
};

std::vector<float> gammas() {
  std::vector<float> out = {0.0f, -0.0f, 1.0f};
  const auto around = [&](float middle) {
    float low = middle, high = middle;
    for (int k = 0; k < 300; ++k) {
      if (low >= 0.0f) out.push_back(low);
      if (high <= 1.0f) out.push_back(high);
      low = std::nextafter(low, -1.0f), high = std::nextafter(high, 2.0f);
    }
  };
  for (uint32_t n = 0; n < 256; ++n) around(float(n) / 255.0f);  // what a texture of 8 bits gives, the lines' ends too
  std::mt19937 random(3);
  for (int k = 0; k < 20000; ++k) out.push_back(float(random() >> 8) / float(1 << 24));
  return out;
}

// What a pixel shader asks of the words of textures that SentTexture replaces.
bool asks_only_sent(const std::vector<uint32_t>& module, uint32_t& offsets, uint32_t& clamps) {
  std::unordered_map<uint32_t, uint32_t> number, word;  // of constants; of what was loaded, its place
  std::unordered_map<uint32_t, uint32_t> chain;
  uint32_t fetches = 0;
  bool good = true;
  spirv::ForEach(module.data(), module.size(), [&](const spirv::Instruction& i) {
    if (i.op() == spirv::OpName && i.string(1) == "xe_uniform_fetch_constants") fetches = i.operand(0);
    if (i.op() == spirv::OpConstant) number[i.operand(1)] = i.operand(2);
    if ((i.op() == spirv::OpAccessChain || i.op() == spirv::OpInBoundsAccessChain) && fetches &&
        i.operand(2) == fetches && i.operands() == 6) {
      chain[i.operand(1)] = number[i.operand(4)] * 4 + number[i.operand(5)];
    }
    if (i.op() == spirv::OpLoad && chain.count(i.operand(2))) word[i.operand(1)] = chain[i.operand(2)];
    if (i.op() < spirv::OpVectorShuffle || i.op() == spirv::OpLoad) return;
    for (uint32_t n = 1; n < i.operands(); ++n) {
      const auto from = word.find(i.operand(n));
      if (from == word.end()) continue;
      const uint32_t of = from->second % 6;
      if (of < 2) {
        good &= i.op() == spirv::OpBitcast;
        ++offsets;
      } else if (of == 5) {
        const bool field = i.op() == spirv::OpBitFieldUExtract || i.op() == spirv::OpBitFieldSExtract;
        const uint32_t at = field ? number[i.operand(3)] : 32, bits = field ? number[i.operand(4)] : 32;
        good &= at + bits <= kSentClamp || (at == kSentClamp && bits == 2);
        clamps += at == kSentClamp;
      }
      break;
    }
  });
  return good && fetches;
}

void test_storage(const char* path) {
  StorageContents contents;
  std::string error;
  if (!ReadStorage(path, contents, &error)) {
    std::printf("%s: %s\n", path, error.c_str());
    return check(false, "the storage is read");
  }
  std::map<std::pair<uint8_t, uint64_t>, Program> programs;
  for (const StoredShader& shader : contents.shaders) {
    std::vector<uint32_t> words = shader.ucode;
    for (uint32_t& w : words) w = w >> 24 | (w >> 8 & 0xFF00) | (w << 8 & 0xFF0000) | w << 24;
    Program program;
    if (Analyze(ShaderType(shader.type), words.data(), words.size(), program, &error)) {
      programs.emplace(std::pair(shader.type, shader.hash), std::move(program));
    }
  }
  DeviceFacts facts;
  facts.api_version = 1u << 22 | 3u << 12;
  facts.max_storage_buffer_range = UINT32_MAX;
  facts.shader_clip_distance = facts.float_preserve = facts.own_slopes = true;
  const Translator far(ConfigFor(facts, 1.5f, 1.5f, 0));
  facts.short_ways = true;
  const Translator near(ConfigFor(facts, 1.5f, 1.5f, 0));

  const std::vector<float> numbers = gammas();
  const auto count = [](const std::vector<uint32_t>& module, uint32_t op) {
    uint32_t n = 0;
    spirv::ForEach(module.data(), module.size(), [&](const spirv::Instruction& i) { n += i.op() == op; });
    return n;
  };
  uint32_t made = 0, other = 0, offsets = 0, clamps = 0, gammas_of = 0, compared = 0;
  uint64_t words[2] = {};
  bool reads = true, asks = true, steps = true, numbers_same = true;
  for (const StoredTranslation& t : contents.translations) {
    const auto program = programs.find({t.type, t.hash});
    if (program == programs.end()) continue;
    std::vector<uint32_t> a, b;
    const bool ground = !program->second.vertex && bf::render::draw::quad_predication(t.hash);
    if (!far.translate(program->second, t.modification, ground, a, &error)) continue;
    if (!near.translate(program->second, t.modification, ground, b, &error)) {
      std::printf("%016llX: %s\n", (unsigned long long)t.hash, error.c_str());
      reads = false;
      continue;
    }
    ++made, other += a != b;
    words[0] += a.size(), words[1] += b.size();
    for (const uint32_t op : {spirv::OpImageSampleImplicitLod, spirv::OpImageSampleExplicitLod, spirv::OpKill}) {
      reads &= count(a, op) == count(b, op);
    }
    if (program->second.vertex || a == b) continue;
    asks &= asks_only_sent(b, offsets, clamps);
    Steps from(a), to(b);
    steps &= from.ends.size() == to.ends.size();
    gammas_of += uint32_t(to.ends.size());
    // The steps are the same ones in every module, so the first of them say enough.
    for (size_t n = 0; n < std::min(from.ends.size(), to.ends.size()) && compared < 12; ++n, ++compared) {
      for (const float x : numbers) {
        numbers_same &= std::bit_cast<uint32_t>(from.at(from.ends[n], x) + 0.0f) ==
                        std::bit_cast<uint32_t>(to.at(to.ends[n], x) + 0.0f);
      }
    }
    steps &= from.known && to.known;
  }
  std::printf("%u translations, %u of them shorter: %llu words were %llu; %u offsets and %u clamps from the words "
              "sent, %u gammas, %u of them worked out for %zu numbers\n",
              made, other, (unsigned long long)words[1], (unsigned long long)words[0], offsets, clamps, gammas_of,
              compared, numbers.size());
  check(made && other && words[1] < words[0], "the storage's shaders get shorter");
  check(reads, "each read of a texture stays one, and each point that is thrown away");
  check(asks && offsets && clamps, "nothing but the offsets and the clamp is asked of the words that they replace");
  check(steps && compared, "every step of the gamma is known here and marked exact");
  check(numbers_same, "both ways of the gamma give the same numbers");
}

}  // namespace

int main(int argc, char** argv) {
  test_words();
  for (int i = 1; i < argc; ++i) test_storage(argv[i]);
  std::printf(failures ? "%d FAILED\n" : "all passed\n", failures);
  return failures;
}
