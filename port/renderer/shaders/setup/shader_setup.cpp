// The setup tool of task T-0043 with the SDK's translator: the reference our own translator is compared with
// (test/compare_translator.cpp). It translates every listed shader outside the game and writes the prepared set.
//
//   bf_shader_setup --config <configuration text> --out <prepared set> <storage file or folder> ...
//
// The inputs and the list are ../shader_list.h's, shared with our own tool (make_set.cpp). The configuration is the
// text the game wrote at its start (translator_config.h), or one of reference.py config.
//
// The translation is the SDK's SPIRVShaderTranslator, run the way NativeXRenderer's worker threads run it: the same
// features and switches, the render scale, the soft shadow fetch constant, the analysis first, and for each pixel
// shader of the ground the quad predication (ShaderCache::Translate). Every shader with microcode is analyzed, also one
// with no listed translation, and its analysis goes into the set as a record of its own (analysis.h, task T-0169).
//
// build_setup.py builds this tool against the SDK of local/reborn-0814 (Reborn 0.4.8.12). It is the last program of
// ours with ReXGlue's translator in it, and no part of the game.

#include "gpu/xenos/pipeline/shader/spirv.h"
#include "gpu/xenos/pipeline/shader/spirv_translator.h"
#include <rex/string/text.h>

#include <chrono>
#include <cstdio>
#include <exception>
#include <iterator>
#include <string>
#include <tuple>

#include "../../draw/src/ground_shaders.h"
#include "../modification.h"
#include "../prepared_set.h"
#include "../translator_config.h"
#include "sdk12_analysis.h"
#include "setup_tool.h"

namespace rg = rex::gpu;

namespace {

using bf_shaders::kPixelParamGenEnable;
using bf_shaders::kPixelParamGenReduced;
using bf_shaders::kPixelParamGenTexelCentre;
using bf_shaders::kVertexNanClip;
using HostType = rg::Shader::HostVertexShaderType;
static_assert(uint32_t(HostType::kVertex) == bf_shaders::kHostVertex);
static_assert(uint32_t(HostType::kPointListAsTriangleStrip) == bf_shaders::kHostPointListAsTriangleStrip);
static_assert(uint32_t(HostType::kRectangleListAsTriangleStrip) == bf_shaders::kHostRectangleListAsTriangleStrip);
// The value of a pixel modification with only param_gen_reduced. 0 on the SDK of Reborn 0.4.8.7, which has no such bit.
template <typename Modification>
uint64_t OnlyReduced() {
  Modification m;
  if constexpr (requires { m.pixel.param_gen_reduced; }) m.pixel.param_gen_reduced = 1;
  return m.value;
}
// As NativeXRenderer's AnalyzeProtected: the SDK's analysis dereferences null on some microcode. No dump of the
// microcode (NativeXRenderer's path is empty unless its dump_shaders setting is on).
bool AnalyzeProtected(rg::Shader& shader, rex::string::StringBuffer& disassembly) {
  static const std::string kNoDump;
#ifdef _WIN32
  __try {
    shader.AnalyzeUcode(disassembly, kNoDump);
    return true;
  } __except (_exception_code() == 0xC0000005u ? 1 : 0) {
    return false;
  }
#else
  shader.AnalyzeUcode(disassembly, kNoDump);
  return true;
#endif
}

bool Analyze(rg::Shader& shader, rex::string::StringBuffer& disassembly, std::string& error) {
  try {
    if (!AnalyzeProtected(shader, disassembly)) error = "access violation";
  } catch (const std::exception& e) {
    error = e.what();
  }
  disassembly.Reset();
  return error.empty();
}

}  // namespace

int main(int argc, char** argv) {
  bf_shaders::setup::Job job;
  if (const int code = bf_shaders::setup::Start(argc, argv, "bf_shader_setup", job)) return code;
  const bf_shaders::TranslatorConfig& config = job.config;
  {
    // The bits modification.h names, against the SDK's own layout.
    rg::SPIRVShaderTranslator::Modification nan_clip, enable, centre;
    nan_clip.vertex.nan_clip = 1;
    enable.pixel.param_gen_enable = 1;
    centre.pixel.param_gen_texel_centre = 1;
    const uint64_t reduced = OnlyReduced<rg::SPIRVShaderTranslator::Modification>();
    if (nan_clip.value != kVertexNanClip || enable.value != kPixelParamGenEnable ||
        centre.value != kPixelParamGenTexelCentre || (config.format >= 3 && reduced != kPixelParamGenReduced)) {
      std::fprintf(stderr, "the SDK's modification has another layout (nan_clip %016llX, param_gen %016llX, texel "
                   "centre %016llX, reduced %016llX)\n", (unsigned long long)nan_clip.value,
                   (unsigned long long)enable.value, (unsigned long long)centre.value,
                   (unsigned long long)reduced);
      return 1;
    }
  }
  rg::SPIRVShaderTranslator::Features features(false);
  bf_shaders::CopyFeatures(config.features, features);
  rg::SPIRVShaderTranslator translator(features, config.native_2x_msaa_with_attachments,
                                       config.native_2x_msaa_no_attachments, config.edram_fragment_shader_interlock);
  translator.SetFractionalResolutionScale(config.scale_x, config.scale_y);
  translator.SetSoftShadowFetchConstant(config.soft_shadow_fetch_constant);
  if (!bf_shaders::ApplyFormat3(translator, config)) {
    std::fprintf(stderr, "this tool's SDK has no translator for a configuration of format %u\n", unsigned(config.format));
    return 1;
  }
  rex::string::StringBuffer disassembly;

  bf_shaders::PreparedSet prepared;
  prepared.SetConfig(job.config_text, bf_shaders::ConfigHash(job.config_text));
  uint64_t failed = 0, shaders_failed = 0;
  const auto start = std::chrono::steady_clock::now();
  // One shader at a time: its analysis, its record, then all of its translations.
  for (const auto& [shader_key, ucode] : job.list.microcode) {
    const auto [type, hash] = shader_key;
    auto it = job.list.translations.lower_bound(std::make_tuple(type, hash, uint64_t(0)));
    auto end = it;
    while (end != job.list.translations.end() && std::get<0>(*end) == type && std::get<1>(*end) == hash) ++end;
    rg::SPIRVShader shader(rex::xenos::ShaderType(type), hash, ucode.data(), ucode.size());
    std::string why;
    if (!Analyze(shader, disassembly, why)) {
      std::fprintf(stderr, "%s shader %016llX: analysis failed: %s\n", type == 0 ? "vertex" : "pixel",
                   (unsigned long long)hash, why.c_str());
      ++shaders_failed;
      failed += uint64_t(std::distance(it, end));
      continue;
    }
    prepared.AddAnalysis({type, hash}, bf_shaders::AnalysisOf(shader));
    bf_shaders::ApplyFormat2(translator, config, type == 1 && bf::render::draw::quad_predication(hash));
    for (; it != end; ++it) {
      const uint64_t modification = std::get<2>(*it);
      rg::Shader::Translation* translation = shader.GetOrCreateTranslation(modification);
      bool translated = false;
      try {
        translated = translator.TranslateAnalyzedShader(*translation);
      } catch (const std::exception& e) {
        std::fprintf(stderr, "translation threw: %s\n", e.what());
      }
      if (!translated || !translation->IsValid()) {
        std::fprintf(stderr, "%s shader %016llX modification %016llX: translation failed\n",
                     type == 0 ? "vertex" : "pixel", (unsigned long long)hash, (unsigned long long)modification);
        ++failed;
        continue;
      }
      prepared.Add({type, hash, modification}, translation->GetTranslatedBinary());
    }
  }
  const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  return bf_shaders::setup::Finish(job, prepared, shaders_failed, failed, seconds);
}
