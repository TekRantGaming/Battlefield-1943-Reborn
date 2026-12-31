// What a shader's microcode reads and writes, found before it is translated: our own of the SDK's
// Shader::AnalyzeUcode (NOTICE.md). It gives the same record (../analysis.h) as the prepared set keeps for every
// shader, and what the translator needs of the control flow. Standard C++20 only.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "../analysis.h"
#include "../prepared_set.h"

namespace bf_shaders::translate {

struct Program {
  bool vertex = false;
  std::vector<uint32_t> words;   // as host values
  uint32_t flow_pairs = 0;       // places at the start that hold control flow
  std::vector<uint32_t> labels;  // the control flow instructions something jumps to, in order, each once
  ShaderAnalysis analysis;

  bool has_label(uint32_t flow_index) const;
};

// `words` are the microcode's words as host values. False with an `error` for words that are no program: an exec
// that names a place outside them, or an opcode the hardware does not have.
bool Analyze(ShaderType type, const uint32_t* words, size_t word_count, Program& program, std::string* error);

}  // namespace bf_shaders::translate
