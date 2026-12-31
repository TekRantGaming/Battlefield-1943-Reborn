// What a shader's microcode reads and writes: see analyze.h.

#include "analyze.h"

#include <algorithm>
#include <bit>

#include "microcode.h"

namespace bf_shaders::translate {

namespace {

class Analyzer {
 public:
  explicit Analyzer(Program& program) : program_(program), a_(program.analysis) {}

  bool run(std::string* error) {
    const std::vector<uint32_t>& words = program_.words;
    // The control flow ends where the first exec's instructions start.
    uint32_t pairs = uint32_t(words.size() / 3);
    std::vector<FlowInstruction> flow = UnpackFlow(words.data(), pairs);
    for (uint32_t i = 0; i < pairs * 2; ++i) {
      if (flow[i].is_exec()) pairs = std::min(pairs, flow[i].exec_address());
      switch (flow[i].op()) {
        case Flow::kLoopStart:
        case Flow::kLoopEnd:
        case Flow::kCondCall:
        case Flow::kCondJmp: program_.labels.push_back(flow[i].target()); break;
        default: break;
      }
    }
    std::sort(program_.labels.begin(), program_.labels.end());
    program_.labels.erase(std::unique(program_.labels.begin(), program_.labels.end()), program_.labels.end());
    program_.flow_pairs = pairs;

    for (uint32_t i = 0; i < pairs * 2; ++i) {
      const FlowInstruction& f = flow[i];
      if (f.is_exec() && !exec(f)) {
        if (error) *error = "an exec names a place outside the program, or an instruction there is none";
        return false;
      }
      if (f.op() == Flow::kLoopStart || f.op() == Flow::kLoopEnd) a_.loop_bitmap |= 1u << f.loop_constant();
      const bool conditional = f.is_exec() || f.op() == Flow::kCondCall || f.op() == Flow::kCondJmp;
      if (conditional && f.when() == When::kBoolConstant) {
        a_.bool_bitmap[f.bool_constant() / 32] |= 1u << (f.bool_constant() % 32);
      }
    }

    if (a_.float_dynamic_addressing) {
      // Any of them can be read, so all of them are there and keep their numbers.
      a_.float_count = 256;
      std::fill(std::begin(a_.float_bitmap), std::end(a_.float_bitmap), ~uint64_t(0));
    } else {
      a_.float_count = 0;
      for (const uint64_t bits : a_.float_bitmap) a_.float_count += uint32_t(std::popcount(bits));
    }
    return true;
  }

 private:
  bool exec(const FlowInstruction& f) {
    uint32_t sequence = f.exec_sequence();
    for (uint32_t i = 0; i < f.exec_count(); ++i, sequence >>= 2) {
      const size_t at = size_t(f.exec_address() + i) * 3;
      if (at + 3 > program_.words.size()) return false;
      const uint32_t* words = program_.words.data() + at;
      if (!(sequence & 1)) {
        alu(ParseAlu(words, program_.vertex));
      } else if (FetchOf(words) == Fetch::kVertexFetch) {
        vertex_fetch(ParseVertexFetch(words, previous_full_));
      } else {
        const Fetch op = FetchOf(words);
        const bool known = op == Fetch::kTextureFetch || (op >= Fetch::kGetBorderColorFraction &&
                                                         op <= Fetch::kGetWeights) ||
                           (op >= Fetch::kSetLod && op <= Fetch::kSetGradientsVertical);
        if (!known) return false;
        const TextureFetchInstruction fetch = ParseTextureFetch(words);
        result(fetch.result);
        operand(fetch.coordinates);
        if (fetch.result.used_result_components()) a_.uses_texture_fetch_instruction_results = true;
      }
    }
    return true;
  }

  void vertex_fetch(const VertexFetchInstruction& fetch) {
    result(fetch.result);
    if (fetch.mini) return;
    operand(fetch.index);
    a_.vertex_fetch_bitmap[fetch.fetch_constant / 32] |= 1u << (fetch.fetch_constant % 32);
  }

  void alu(const AluInstruction& alu) {
    a_.kills_pixels |= alu.vector_kills() || alu.scalar_kills();
    result(alu.vector_result);
    result(alu.scalar_result);
    for (uint32_t i = 0; i < alu.vector_operand_count; ++i) operand(alu.vector_operands[i]);
    for (uint32_t i = 0; i < alu.scalar_operand_count; ++i) operand(alu.scalar_operands[i]);
  }

  void operand(const Operand& o) {
    if (o.source == Source::kRegister) {
      reg(o.index, o.address);
    } else if (o.address == Address::kAbsolute) {
      a_.float_bitmap[o.index / 64] |= uint64_t(1) << (o.index % 64);
    } else {
      a_.float_dynamic_addressing = true;
    }
  }

  void reg(uint32_t index, Address address) {
    if (address == Address::kAbsolute) {
      a_.register_static_address_bound = std::max(a_.register_static_address_bound, index + 1);
    } else {
      a_.uses_register_dynamic_addressing = true;
    }
  }

  void result(const Result& r) {
    const uint32_t mask = r.used_write_mask();
    if (!mask) return;
    switch (r.target) {
      case Target::kRegister: reg(r.index, r.address); break;
      case Target::kInterpolator: a_.writes_interpolators |= 1u << r.index; break;
      case Target::kPointSizeEdgeFlagKillVertex: a_.writes_point_size_edge_flag_kill_vertex |= mask; break;
      case Target::kExportData: a_.memexport_eM_written |= uint8_t(1u << r.index); break;
      case Target::kColor: a_.writes_color_targets |= 1u << r.index; break;
      case Target::kDepth: a_.writes_depth = true; break;
      default: break;
    }
  }

  Program& program_;
  ShaderAnalysis& a_;
  uint32_t previous_full_[3] = {};
};

}  // namespace

bool Program::has_label(uint32_t flow_index) const {
  return std::binary_search(labels.begin(), labels.end(), flow_index);
}

bool Analyze(ShaderType type, const uint32_t* words, size_t word_count, Program& program, std::string* error) {
  program = {};
  program.vertex = type == ShaderType::kVertex;
  program.words.assign(words, words + word_count);
  return Analyzer(program).run(error);
}

}  // namespace bf_shaders::translate
