// NativeXRenderer - see glsl.h.

#include "glsl.h"

#include <rex/logging.h>

#include <SPIRV/GlslangToSpv.h>
#include <StandAlone/ResourceLimits.h>
#include <glslang/Public/ShaderLang.h>

#include <cstdlib>
#include <mutex>
#include <string>

namespace native_x_renderer {

std::vector<uint32_t> CompileGlsl(GlslStage stage, std::string_view source, const char* name) {
  static std::once_flag initialized;
  std::call_once(initialized, [] { glslang::InitializeProcess(); });

  EShLanguage language = stage == GlslStage::kVertex   ? EShLangVertex
                         : stage == GlslStage::kCompute ? EShLangCompute
                                                        : EShLangFragment;
  glslang::TShader shader(language);
  std::string text(source);
  // NXR_SKY_DEFINES (a developer's, sky.cpp MakeShader) for the weather's other passes too, to set their old ways
  // beside the new (D648).
  static const std::string defines = [] {
    const char* v = std::getenv("NXR_SKY_DEFINES");
    std::string out;
    for (std::string rest = v ? v : ""; !rest.empty();) {
      const size_t comma = rest.find(',');
      if (const std::string one = rest.substr(0, comma); !one.empty()) out += "#define " + one + "\n";
      rest = comma == std::string::npos ? "" : rest.substr(comma + 1);
    }
    return out;
  }();
  const std::string_view pass(name ? name : "");
  if (!defines.empty() && text.rfind("#version", 0) == 0 &&
      (pass.find("ground fog") != pass.npos || pass.find("particles") != pass.npos || pass.find("sun rays") != pass.npos)) {
    const size_t eol = text.find('\n');
    if (eol != std::string::npos) text.insert(eol + 1, defines);
  }
  const char* strings[] = {text.c_str()};
  shader.setStrings(strings, 1);
  shader.setEnvInput(glslang::EShSourceGlsl, language, glslang::EShClientVulkan, 100);
  shader.setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_1);
  shader.setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_3);
  auto messages = EShMessages(EShMsgSpvRules | EShMsgVulkanRules);
  if (!shader.parse(&glslang::DefaultTBuiltInResource, 450, false, messages)) {
    REXLOG_ERROR("[native_x_renderer] GLSL {}: {}", name, shader.getInfoLog());
    return {};
  }
  glslang::TProgram program;
  program.addShader(&shader);
  if (!program.link(messages)) {
    REXLOG_ERROR("[native_x_renderer] GLSL {} (link): {}", name, program.getInfoLog());
    return {};
  }
  std::vector<uint32_t> spirv;
  glslang::GlslangToSpv(*program.getIntermediate(language), spirv);
  return spirv;
}

}  // namespace native_x_renderer
