// Tests of the read that asks which tile of the burnt marks a square of the ground has (translate/tile_index.h).
//
//   test_tile_index [<storage>...]
//
// Programs made here show what is found and what is not. The numbers of both ways to read are worked out for every
// rounding that a card may have. With a storage (NativeXRenderer's .pipelines) every translation of it is made with
// TranslatorConfig::exact_tiles and without: where nothing was found it is the same to the bit, and where something was,
// it has the same reads of textures.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "../../draw/src/ground_shaders.h"
#include "../spirv_module.h"
#include "../storage_reader.h"
#include "../translate/microcode.h"
#include "../translate/tile_index.h"
#include "../translate/translator.h"

using namespace bf_shaders;
using namespace bf_shaders::translate;

namespace {

int failures = 0;

void check(bool ok, const char* what) {
  std::printf("%s\t%s\n", ok ? "pass" : "FAIL", what);
  failures += !ok;
}

// A small program, instruction by instruction.
struct Source {
  bool is_register;
  uint32_t index;
  const char* components;  // four of xyzw
};
const Source kNone = {true, 0, "xyzw"};
Source r(uint32_t index, const char* components = "xyzw") { return {true, index, components}; }
Source c(uint32_t index, const char* components = "xyzw") { return {false, index, components}; }

struct Made {
  std::vector<uint32_t> code;
  uint32_t fetches = 0, count = 0;

  void fetch(uint32_t to, uint32_t from, uint32_t constant, bool x_and_y) {
    const uint32_t kept = 7, swizzle = x_and_y ? 0 | 1 << 3 | kept << 6 | kept << 9 : 0 | 1 << 3 | 2 << 6 | 3 << 9;
    fetches |= 1u << count++;
    code.insert(code.end(), {1u | from << 5 | to << 12 | 1u << 19 | constant << 20 | 0u << 26 | 1u << 28 | 2u << 30,
                             swizzle | 3u << 12 | 3u << 14 | 3u << 16 | 7u << 18 | 1u << 28, 1u << 14});
  }
  void alu(Vector op, uint32_t to, uint32_t mask, Source a, Source b = kNone, Source d = kNone, bool exports = false) {
    const Source* sources[3] = {&a, &b, &d};
    uint32_t words[3] = {to | uint32_t(exports) << 15 | mask << 16 | uint32_t(Scalar::kRetainPrev) << 26, 0, uint32_t(op) << 24};
    for (uint32_t i = 0; i < 3; ++i) {
      const Source& s = *sources[i];
      uint32_t swizzle = 0;
      for (uint32_t k = 0; k < 4; ++k) {
        const uint32_t component = uint32_t(std::string("xyzw").find(s.components[k]));
        swizzle |= (component + 4 - k) % 4 << k * 2;
      }
      words[1] |= swizzle << (16 - i * 8);
      words[2] |= s.index << (16 - i * 8) | uint32_t(s.is_register) << (31 - i);
    }
    ++count;
    code.insert(code.end(), words, words + 3);
  }

  // Execs of six at most, the last one the end. `flow` is their kind: 1 always, 5 under the predicate.
  Program program(uint32_t flow = 1) const {
    std::vector<uint32_t> parts;
    const uint32_t execs = (count + 5) / 6 + 1, pairs = (execs + 1) / 2;
    for (uint32_t first = 0; first < count; first += 6) {
      const uint32_t n = std::min(count - first, 6u);
      uint32_t sequence = 0;
      for (uint32_t k = 0; k < n; ++k) sequence |= (fetches >> (first + k) & 1) << k * 2;
      parts.insert(parts.end(), {pairs + first | n << 12 | sequence << 16, flow << 12 | (flow == 5 ? 1u << 10 : 0)});
    }
    parts.insert(parts.end(), {pairs, 2u << 12});  // the end, with nothing in it
    parts.resize(size_t(pairs) * 4);
    std::vector<uint32_t> words;
    for (uint32_t i = 0; i < pairs; ++i) {
      const uint32_t* p = parts.data() + size_t(i) * 4;
      words.insert(words.end(), {p[0], p[1] | p[2] << 16, p[2] >> 16 | p[3] << 16});
    }
    words.insert(words.end(), code.begin(), code.end());
    Program out;
    std::string error;
    if (!Analyze(ShaderType::kPixel, words.data(), words.size(), out, &error)) {
      std::printf("%s\n", error.c_str());
      check(false, "a program made here is one");
    }
    return out;
  }
};

enum class Fault { kNothing, kOtherPlace, kNoFraction, kOneAxis, kOverwritten, kNoTexel, kOffset };

Made ground(Fault fault) {
  Made m;
  m.fetch(1, 0, 2, true);  // the tile's number
  if (fault == Fault::kOverwritten) m.alu(Vector::kAdd, 0, 0b0011, r(0), c(4));
  if (fault == Fault::kOffset) m.alu(Vector::kAdd, 2, 0b0011, r(0), c(4));
  const uint32_t from = fault == Fault::kOtherPlace ? 5 : fault == Fault::kOffset ? 2 : 0;
  m.alu(Vector::kMul, 2, 0b0011, r(from), c(0));
  m.alu(fault == Fault::kNoFraction ? Vector::kFloor : Vector::kFrc, 2, fault == Fault::kOneAxis ? 0b0001 : 0b0011, r(2));
  m.alu(Vector::kMad, 2, 0b0011, r(fault == Fault::kNoTexel ? 6 : 1), c(1, "xxxx"), r(2));
  m.alu(Vector::kMul, 2, 0b0011, r(2), c(2));
  m.fetch(3, 2, 3, false);  // the mark
  m.alu(Vector::kMax, 0, 0b1111, r(3), r(3), kNone, true);
  return m;
}

void test_made() {
  auto found = [](Fault fault, uint32_t flow = 1) {
    const Program program = ground(fault).program(flow);
    const std::vector<uint32_t> places = FindTileIndexFetches(program);
    return places.size() == 1 && places[0] == program.flow_pairs ? 1 : places.empty() ? 0 : -1;
  };
  check(found(Fault::kNothing) == 1, "the read of a tile's number is found");
  check(found(Fault::kNothing, 5) == 1, "behind a condition too");
  check(found(Fault::kOtherPlace) == 0, "not when the fraction is of another place");
  check(found(Fault::kNoFraction) == 0, "not without a fraction");
  check(found(Fault::kOneAxis) == 0, "not with a fraction across alone");
  check(found(Fault::kOverwritten) == 0 && found(Fault::kOffset) == 0, "not when the place was moved between");
  check(found(Fault::kNoTexel) == 0, "not when the texel goes elsewhere");
}

// What the shader works out, and what a card may make of it: the coordinate in 1/256 of a texel, to the nearest or down.
void test_numbers() {
  std::mt19937 random(11);
  uint32_t wrong_new = 0, wrong_old = 0, asked = 0;
  float widest = 0.0f;
  for (const uint32_t size : {16u, 32u, 48u, 64u, 100u, 128u, 256u}) {
    const float squares = float(size);
    std::vector<float> places;
    for (uint32_t n = 1; n < size; ++n) {
      float low = float(n) / squares, high = low;
      for (int k = 0; k < 40; ++k) {
        places.push_back(low), places.push_back(high);
        low = std::nextafter(low, 0.0f), high = std::nextafter(high, 1.0f);
      }
      for (int k = -40; k < 40; ++k) places.push_back((float(n) + float(k) / 4096.0f) / squares);
    }
    for (int k = 0; k < 20000; ++k) places.push_back(float(random() >> 8) / float(1 << 24));
    for (const float at : places) {
      const float scaled = at * squares, square = std::floor(scaled);
      if (square >= squares) continue;
      const float now = (square + 0.5f) / squares, before = at + kRoundingOffset / squares;
      ++asked;
      for (const float added : {0.0f, 0.5f}) {
        const auto texel = [&](float u) { return std::floor(std::floor(u * squares * 256.0f + added) / 256.0f); };
        wrong_new += texel(now) != square;
        if (texel(before) == square) continue;
        ++wrong_old;
        widest = std::max(widest, square + 1.0f - scaled);
      }
    }
  }
  std::printf("%u places; as it was a card reads the next square's tile up to %.5f of a square before the edge, %.1f cm of 32 m\n",
              asked, widest, widest * 3200.0f);
  check(!wrong_new, "every card reads the tile of the square that the fraction is of");
  check(wrong_old && widest > 1.4f / 1024.0f && widest < 4.0f / 1024.0f, "as it was none did, in a strip before each edge");
}

void test_storage(const char* path) {
  StorageContents contents;
  std::string error;
  if (!ReadStorage(path, contents, &error)) {
    std::printf("%s: %s\n", path, error.c_str());
    return check(false, "the storage is read");
  }
  std::map<std::pair<uint8_t, uint64_t>, Program> programs;
  std::map<uint64_t, uint32_t> found;
  uint32_t of_ground = 0, pixel = 0;
  bool one = true;
  for (const StoredShader& shader : contents.shaders) {
    std::vector<uint32_t> words = shader.ucode;
    for (uint32_t& w : words) w = w >> 24 | (w >> 8 & 0xFF00) | (w << 8 & 0xFF0000) | w << 24;
    Program program;
    if (!Analyze(ShaderType(shader.type), words.data(), words.size(), program, &error)) continue;
    const std::vector<uint32_t> places = FindTileIndexFetches(program);
    pixel += !program.vertex;
    one &= places.size() <= 1 && (!program.vertex || places.empty());
    if (!places.empty()) {
      found[shader.hash] = places[0];
      of_ground += bf::render::draw::quad_predication(shader.hash);
    }
    programs.emplace(std::pair(shader.type, shader.hash), std::move(program));
  }
  std::printf("%s: %zu of %u pixel shaders ask for a tile, %u of them on the ground's list\n", path, found.size(), pixel, of_ground);
  check(one && found.size() > 200 && of_ground > 160, "the ground's shaders are found, one read in each");

  DeviceFacts facts;
  facts.api_version = 1u << 22 | 3u << 12;
  facts.max_storage_buffer_range = UINT32_MAX;
  facts.shader_clip_distance = facts.float_preserve = facts.own_slopes = facts.short_ways = true;
  const Translator before(ConfigFor(facts, 1.5f, 1.5f, 0));
  facts.exact_tiles = true;
  const Translator now(ConfigFor(facts, 1.5f, 1.5f, 0));
  const auto count = [](const std::vector<uint32_t>& module, uint32_t op) {
    uint32_t n = 0;
    spirv::ForEach(module.data(), module.size(), [&](const spirv::Instruction& i) { n += i.op() == op; });
    return n;
  };
  uint32_t made = 0, changed = 0;
  bool same = true, reads = true;
  for (const StoredTranslation& t : contents.translations) {
    const auto program = programs.find({t.type, t.hash});
    if (program == programs.end()) continue;
    const bool ground = !program->second.vertex && bf::render::draw::quad_predication(t.hash);
    std::vector<uint32_t> a, b;
    if (!before.translate(program->second, t.modification, ground, a, &error)) continue;
    reads &= now.translate(program->second, t.modification, ground, b, &error);
    ++made;
    const bool has = t.type == 1 && found.count(t.hash);
    same &= (a == b) == !has;
    if (!has) continue;
    ++changed;
    // The one read has a level of its own now: of the unsigned and of the signed picture.
    reads &= count(a, spirv::OpImageSampleImplicitLod) == count(b, spirv::OpImageSampleImplicitLod) + 2 &&
             count(a, spirv::OpImageSampleExplicitLod) + 2 == count(b, spirv::OpImageSampleExplicitLod);
  }
  std::printf("%u translations, %u of them read a tile's number\n", made, changed);
  check(same && made > changed, "every other shader stays the same to the bit");
  check(reads && changed, "and these have the same reads");
}

}  // namespace

int main(int argc, char** argv) {
  test_made();
  test_numbers();
  for (int i = 1; i < argc; ++i) test_storage(argv[i]);
  std::printf(failures ? "%d FAILED\n" : "all passed\n", failures);
  return failures;
}
