// Our own translator of the game's shaders: Xbox 360 GPU microcode into SPIR-V, with no ReXGlue in the program.
//
// It writes the module the SDK's SPIRVShaderTranslator writes (Reborn 0.4.8.12, VERIFIED byte for byte over every
// shader of the game, test/compare_translator.cpp), for what this game and our renderer ask for:
// - vertex shaders for plain draws, point lists and rectangle lists as triangle strips, and pixel shaders;
// - every setting ConfigFor (../translator_config.h) can give: SPIR-V 1.0, 1.3 and 1.5, one, two or four bindings of
//   the shared memory, the clip distance of bad positions, the render scale, the soft shadow filter, the ground's
//   quads;
// - no tessellation, no memory export, no user clip planes and no EDRAM in the shader. `translate` refuses those.
//
// It is made from the SDK's translator: Xenia's and ReXGlue's work (BSD, NOTICE.md). Standard C++20 only.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "../translator_config.h"
#include "analyze.h"

namespace bf_shaders::translate {

class Translator {
 public:
  // False with an `error` for a configuration this translator does not make shaders for.
  static bool Supports(const TranslatorConfig& config, std::string* error);

  explicit Translator(const TranslatorConfig& config) : config_(config) {}

  // The module for one modification (../modification.h). `quad_predication`: the shader is one of the ground's
  // (draw/src/ground_shaders.h). Can be called on several threads at once.
  bool translate(const Program& program, uint64_t modification, bool quad_predication, std::vector<uint32_t>& spirv,
                 std::string* error) const;

 private:
  TranslatorConfig config_;
};

}  // namespace bf_shaders::translate
