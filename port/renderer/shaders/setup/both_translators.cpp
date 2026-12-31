// Our own translator and the SDK's side by side in one program: every shader of a list in every form asked for, made by
// both and compared word for word, with nothing stored. For more shaders and forms than a prepared set can hold (test
// compare_translator.cpp reads a set). Built against the SDK of local/reborn-0814 by setup/build_setup.py, and run by
// reference.py both. A test: no part of the game.
//
//   bf_both_translators --config <configuration text> --out <report.tsv> [--threads <n>] [--forms <n>] [--seed <n>]
//                       [--modules <folder>] <storage file or folder> ...
//
// The forms of a shader are the listed ones with those AddForms adds, and --forms more with bits drawn at random from
// what a draw may ask for (modification.h). The report has one line for each shader or form that is not equal. With
// --modules both modules of the first of them are written there, for spirv-dis.
//
// Two differences are known and counted for themselves. In both the SDK writes a module that spirv-val refuses, and ours
// is right. No run has met either:
// - a rectangle list's vertex shader with jumps: the phi of its loop has one entry too few;
// - a vertex fetch of one component of a 32 bit integer format, or with an exponent: OpVectorTimesScalar of a scalar,
//   where ours has OpFMul.
#include "gpu/xenos/pipeline/shader/spirv.h"
#include "gpu/xenos/pipeline/shader/spirv_translator.h"
#include <rex/string/text.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include "../../draw/src/ground_shaders.h"
#include "../modification.h"
#include "sdk12_analysis.h"
#include "../setup/setup_tool.h"
#include "../spirv_module.h"
#include "../translate/translator.h"

namespace rg = rex::gpu;

namespace {

using bf_shaders::ShaderAnalysis;
using Words = std::vector<uint32_t>;

// A small generator with the same numbers on every machine (splitmix64).
struct Random {
  uint64_t state;
  uint64_t next() {
    uint64_t z = state += 0x9E3779B97F4A7C15u;
    z = (z ^ z >> 30) * 0xBF58476D1CE4E5B9u;
    z = (z ^ z >> 27) * 0x94D049BB133111EBu;
    return z ^ z >> 31;
  }
  uint64_t below(uint64_t n) { return next() % n; }
  bool one_in(uint64_t n) { return below(n) == 0; }
};

// 16 bits of interpolators: those the shader has, all, none, or any.
uint64_t interpolators(Random& random, uint32_t natural) {
  switch (random.below(4)) {
    case 0:
      return natural & 0xFFFF;
    case 1:
      return 0xFFFF;
    case 2:
      return natural & random.next() & 0xFFFF;
    default:
      return random.next() & 0xFFFF;
  }
}

uint64_t random_form(Random& random, uint8_t type, const ShaderAnalysis& a, const bf_shaders::TranslatorConfig& c) {
  const uint64_t dynamic = a.uses_register_dynamic_addressing ? 1 + random.below(64) : 0;
  if (type == uint8_t(bf_shaders::ShaderType::kVertex)) {
    static constexpr uint32_t kTypes[] = {bf_shaders::kHostVertex, bf_shaders::kHostPointListAsTriangleStrip,
                                          bf_shaders::kHostRectangleListAsTriangleStrip};
    uint64_t m = interpolators(random, a.writes_interpolators) | dynamic << 17 | uint64_t(kTypes[random.below(3)]) << 32;
    if (random.one_in(2)) m |= uint64_t(1) << 16;
    if (c.features.clip_distance && random.one_in(2)) m |= bf_shaders::kVertexNanClip;
    return m;
  }
  uint64_t m = interpolators(random, 0xFFFF) | dynamic << 32;
  if (random.one_in(3)) m |= (random.next() & m & 0xFFFF) << 16;
  if (random.one_in(2)) {
    m |= bf_shaders::kPixelParamGenEnable | random.below(16) << 41 | random.below(2) << 45;
    if (random.one_in(2)) m |= bf_shaders::kPixelParamGenTexelCentre;
    if (random.one_in(2)) m |= bf_shaders::kPixelParamGenReduced;
  }
  if (random.one_in(4)) m |= uint64_t(1) << 46;  // the early depth hint
  return m;
}

bool analyze_protected(rg::Shader& shader, rex::string::StringBuffer& text) {
  static const std::string kNoDump;
#ifdef _WIN32
  __try {
    shader.AnalyzeUcode(text, kNoDump);
    return true;
  } __except (_exception_code() == 0xC0000005u ? 1 : 0) {
    return false;
  }
#else
  shader.AnalyzeUcode(text, kNoDump);
  return true;
#endif
}

bool analyze(rg::Shader& shader, rex::string::StringBuffer& text, std::string& error) {
  error.clear();
  try {
    if (!analyze_protected(shader, text)) error = "access violation";
  } catch (const std::exception& e) {
    error = e.what();
  }
  text.Reset();
  return error.empty();
}

bool translate_protected(rg::SPIRVShaderTranslator& translator, rg::Shader::Translation& translation) {
#ifdef _WIN32
  __try {
    return translator.TranslateAnalyzedShader(translation);
  } __except (_exception_code() == 0xC0000005u ? 1 : 0) {
    return false;
  }
#else
  return translator.TranslateAnalyzedShader(translation);
#endif
}

struct Counts {
  std::atomic<uint64_t> shaders{0}, analyses_equal{0}, both_refuse_shader{0}, shaders_differ{0};
  std::atomic<uint64_t> equal[2]{}, differ[2]{}, ours_refused{0}, theirs_failed{0}, both_refused{0};
  std::atomic<uint64_t> phi{0}, product{0};  // the known slips
  std::atomic<uint64_t> listed{0}, random{0};
};

struct Report {
  std::mutex lock;
  std::ofstream file;
  std::filesystem::path modules;
  unsigned written = 0;

  void line(uint8_t type, uint64_t hash, const std::string& form, const std::string& what) {
    char name[64];
    std::snprintf(name, sizeof(name), "%s\t%016llX\t", type ? "pixel" : "vertex", (unsigned long long)hash);
    std::lock_guard hold(lock);
    file << name << form << '\t' << what << '\n';
  }
  void keep(uint8_t type, uint64_t hash, uint64_t modification, const Words& ours, const Words& theirs) {
    std::lock_guard hold(lock);
    if (modules.empty() || written >= 40) return;
    ++written;
    for (const auto& [whose, words] : {std::pair("ours", &ours), std::pair("theirs", &theirs)}) {
      char name[96];
      std::snprintf(name, sizeof(name), "%s_%016llX_%016llX_%s.spv", type ? "ps" : "vs", (unsigned long long)hash,
                    (unsigned long long)modification, whose);
      std::ofstream(modules / name, std::ios::binary)
          .write(reinterpret_cast<const char*>(words->data()), std::streamsize(words->size() * 4));
    }
  }
};

std::string hex(uint64_t value) {
  char text[24];
  std::snprintf(text, sizeof(text), "%016llX", (unsigned long long)value);
  return text;
}

// Where two modules part: the word, the instruction it is in and its opcode, of each.
std::string parting(const Words& ours, const Words& theirs) {
  size_t at = bf_shaders::spirv::kHeaderWords;
  while (at < ours.size() && at < theirs.size() && ours[at] == theirs[at]) ++at;
  const auto op = [at](const Words& module) {
    uint32_t found = 0;
    bf_shaders::spirv::ForEach(module.data(), module.size(), [&](const bf_shaders::spirv::Instruction& i) {
      if (i.at <= at) found = i.op();
    });
    return std::to_string(found);
  };
  return "differs at word " + std::to_string(at) + ", op ours " + op(ours) + " theirs " + op(theirs) + ", words " +
         std::to_string(ours.size()) + " and " + std::to_string(theirs.size());
}

// Whether two modules are equal but for the SDK's two known slips, and which they have: bit 0 the phi, bit 1 the product.
// 0 when they differ in any other way.
unsigned known_slips(const Words& ours, const Words& theirs) {
  constexpr size_t kHeader = bf_shaders::spirv::kHeaderWords;
  if (ours.size() < kHeader || theirs.size() < kHeader || !std::equal(ours.begin(), ours.begin() + kHeader, theirs.begin())) {
    return 0;
  }
  unsigned slips = 0;
  size_t a = kHeader, b = kHeader;
  while (a < ours.size() && b < theirs.size()) {
    const uint32_t our_op = ours[a] & 0xFFFF, their_op = theirs[b] & 0xFFFF;
    const size_t our_words = ours[a] >> 16, their_words = theirs[b] >> 16;
    if (!our_words || !their_words || a + our_words > ours.size() || b + their_words > theirs.size()) return 0;
    if (our_op == 245 && their_op == 245 && our_words == their_words + 2) {  // OpPhi
      slips |= 1;
    } else if (our_op == 133 && their_op == 142 && our_words == their_words) {  // OpFMul, OpVectorTimesScalar
      slips |= 2;
    } else if (ours[a] != theirs[b]) {
      return 0;
    }
    if (!std::equal(theirs.begin() + ptrdiff_t(b) + 1, theirs.begin() + ptrdiff_t(b + their_words),
                    ours.begin() + ptrdiff_t(a) + 1)) {
      return 0;
    }
    a += our_words;
    b += their_words;
  }
  return a == ours.size() && b == theirs.size() ? slips : 0;
}

}  // namespace

int main(int argc, char** argv) {
  uint64_t forms = 0, seed = 1;
  std::filesystem::path modules;
  std::vector<char*> rest{argv[0]};
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--forms") && i + 1 < argc) {
      forms = std::strtoull(argv[++i], nullptr, 10);
    } else if (!std::strcmp(argv[i], "--seed") && i + 1 < argc) {
      seed = std::strtoull(argv[++i], nullptr, 10);
    } else if (!std::strcmp(argv[i], "--modules") && i + 1 < argc) {
      modules = argv[++i];
    } else {
      rest.push_back(argv[i]);
    }
  }
  bf_shaders::setup::Job job;
  if (const int code = bf_shaders::setup::Start(int(rest.size()), rest.data(), "bf_both_translators", job)) return code;
  const bf_shaders::TranslatorConfig& config = job.config;
  std::string error;
  if (!bf_shaders::translate::Translator::Supports(config, &error)) return std::printf("%s\n", error.c_str()), 2;
  const bf_shaders::translate::Translator our_translator(config);

  Report report;
  report.file.open(job.out_path, std::ios::binary);
  if (!report.file) return std::printf("%s cannot be written\n", job.out_path.string().c_str()), 2;
  report.file << "type\tshader\tmodification\twhat\n";
  if (!modules.empty()) std::filesystem::create_directories(modules);
  report.modules = modules;

  std::vector<const std::pair<const bf_shaders::ShaderList::Shader, Words>*> shaders;
  for (const auto& shader : job.list.microcode) shaders.push_back(&shader);
  Counts counts;
  std::atomic<size_t> next{0};
  std::atomic<bool> good{true};
  std::atomic<int64_t> our_time{0}, their_time{0};

  const auto work = [&] {
    using Clock = std::chrono::steady_clock;
    rg::SPIRVShaderTranslator::Features features(false);
    bf_shaders::CopyFeatures(config.features, features);
    rg::SPIRVShaderTranslator their_translator(features, config.native_2x_msaa_with_attachments,
                                               config.native_2x_msaa_no_attachments,
                                               config.edram_fragment_shader_interlock);
    their_translator.SetFractionalResolutionScale(config.scale_x, config.scale_y);
    their_translator.SetSoftShadowFetchConstant(config.soft_shadow_fetch_constant);
    if (!bf_shaders::ApplyFormat3(their_translator, config)) {
      good = false;
      return;
    }
    rex::string::StringBuffer text;
    for (size_t n; (n = next++) < shaders.size();) {
      const auto& [key, ucode] = *shaders[n];
      const auto [type, hash] = key;
      ++counts.shaders;
      rg::SPIRVShader shader(rex::xenos::ShaderType(type), hash, ucode.data(), ucode.size());
      std::string their_error, our_error;
      const bool theirs_good = analyze(shader, text, their_error);
      Words host(ucode.size());
      for (size_t i = 0; i < ucode.size(); ++i) {
        const uint32_t w = ucode[i];
        host[i] = w >> 24 | (w >> 8 & 0xFF00) | (w << 8 & 0xFF0000) | w << 24;
      }
      bf_shaders::translate::Program program;
      const bool ours_good = bf_shaders::translate::Analyze(bf_shaders::ShaderType(type), host.data(), host.size(),
                                                            program, &our_error);
      if (theirs_good != ours_good) {
        ++counts.shaders_differ;
        report.line(type, hash, "analysis", ours_good ? "only ours takes it, theirs: " + their_error
                                                      : "only theirs takes it, ours: " + our_error);
        continue;
      }
      if (!ours_good) {
        ++counts.both_refuse_shader;
        report.line(type, hash, "analysis", "both refuse it, ours: " + our_error + ", theirs: " + their_error);
        continue;
      }
      if (program.analysis == bf_shaders::AnalysisOf(shader)) {
        ++counts.analyses_equal;
      } else {
        ++counts.shaders_differ;
        report.line(type, hash, "analysis", "differs");
      }
      const bool quad = type == 1 && bf::render::draw::quad_predication(hash);
      bf_shaders::ApplyFormat2(their_translator, config, quad);

      std::set<uint64_t> wanted;
      for (auto it = job.list.translations.lower_bound({type, hash, 0});
           it != job.list.translations.end() && std::get<0>(*it) == type && std::get<1>(*it) == hash; ++it) {
        wanted.insert(std::get<2>(*it));
      }
      counts.listed += wanted.size();
      Random random{seed ^ hash * 0x9E3779B97F4A7C15u ^ type};
      for (uint64_t i = 0; i < forms; ++i) {
        counts.random += wanted.insert(random_form(random, type, program.analysis, config)).second;
      }
      for (const uint64_t modification : wanted) {
        Words ours, theirs;
        auto at = Clock::now();
        const bool made = our_translator.translate(program, modification, quad, ours, &our_error);
        our_time += (Clock::now() - at).count();
        at = Clock::now();
        rg::Shader::Translation* translation = shader.GetOrCreateTranslation(modification);
        bool translated = false;
        their_error = "translation failed";
        try {
          translated = translate_protected(their_translator, *translation) && translation->IsValid();
        } catch (const std::exception& e) {
          their_error = e.what();
        }
        their_time += (Clock::now() - at).count();
        if (translated) {
          const auto& binary = translation->GetTranslatedBinary();
          theirs.resize(binary.size() / 4);
          std::memcpy(theirs.data(), binary.data(), theirs.size() * 4);
        }
        shader.DestroyTranslation(modification);
        if (!made && !translated) {
          ++counts.both_refused;
        } else if (!made) {
          ++counts.ours_refused;
          report.line(type, hash, hex(modification), "only theirs makes it, ours: " + our_error);
        } else if (!translated) {
          ++counts.theirs_failed;
          report.line(type, hash, hex(modification), "only ours makes it, theirs: " + their_error);
        } else if (ours == theirs) {
          ++counts.equal[type];
        } else if (const unsigned slips = known_slips(ours, theirs)) {
          counts.phi += slips & 1;
          counts.product += slips >> 1;
          report.line(type, hash, hex(modification), std::string("known:") + (slips & 1 ? " the SDK's phi lacks an entry" : "") +
                                                         (slips & 2 ? " the SDK multiplies a scalar as a vector" : ""));
        } else {
          ++counts.differ[type];
          report.line(type, hash, hex(modification), parting(ours, theirs));
          report.keep(type, hash, modification, ours, theirs);
        }
      }
    }
  };

  const auto start = std::chrono::steady_clock::now();
  std::vector<std::thread> threads;
  for (unsigned i = 0; i < std::max(1u, job.threads); ++i) threads.emplace_back(work);
  for (std::thread& t : threads) t.join();
  if (!good) return std::puts("the SDK's translator has no such configuration"), 2;
  const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  const auto n = [](const std::atomic<uint64_t>& value) { return (unsigned long long)value.load(); };
  std::printf("shaders: %llu, %llu analyses equal, %llu refused by both, %llu differ\n", n(counts.shaders),
              n(counts.analyses_equal), n(counts.both_refuse_shader), n(counts.shaders_differ));
  std::printf("forms: %llu listed, %llu at random\n", n(counts.listed), n(counts.random));
  std::printf("vertex: %llu equal, %llu differ; pixel: %llu equal, %llu differ; only theirs %llu, only ours %llu, neither "
              "%llu\n", n(counts.equal[0]), n(counts.differ[0]), n(counts.equal[1]), n(counts.differ[1]),
              n(counts.ours_refused), n(counts.theirs_failed), n(counts.both_refused));
  std::printf("forms the SDK makes wrong in a known way: %llu by a phi, %llu by a product\n", n(counts.phi),
              n(counts.product));
  std::printf("%.1f s on %u threads; one thread would need %.1f s for ours, %.1f s for theirs\n", seconds,
              std::max(1u, job.threads), double(our_time) / 1e9, double(their_time) / 1e9);
  const bool same = !counts.shaders_differ && !counts.differ[0] && !counts.differ[1] && !counts.ours_refused &&
                    !counts.theirs_failed && counts.equal[0] + counts.equal[1];
  return same ? 0 : 1;
}
