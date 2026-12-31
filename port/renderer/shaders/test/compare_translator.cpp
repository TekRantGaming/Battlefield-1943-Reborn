// Our own translator (translate/) against the SDK's: every translation of a prepared set that the SDK's translator
// made, made again by ours and compared word for word, and the analysis of every shader. Built and run by run.py.
//
//   compare_translator <prepared set> <storage>... [--out <folder>] [--ours <prepared set>]
//
// The set names the translator's configuration. The storages (NativeXRenderer's .pipelines files, or folders with
// them) give the microcode. With --out both modules of a translation that differs are written there, for spirv-dis.
//
// The game's shaders are of our own format (translator_config.h, format 4), which the SDK's translator does not make. So
// each translation is made in that format too, and may differ in the places of the system constants alone. --ours writes
// these as a set, for compare_variants and spirv-val.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include "../../draw/src/ground_shaders.h"
#include "../prepared_set.h"
#include "../spirv_module.h"
#include "../storage_reader.h"
#include "../translate/translator.h"
#include "../translator_config.h"

using namespace bf_shaders;

namespace {

using Words = std::vector<uint32_t>;

void write(const std::filesystem::path& folder, const TranslationKey& key, const char* whose, const Words& module) {
  char name[96];
  std::snprintf(name, sizeof(name), "%s_%016llX_%016llX_%s.spv", key.type ? "ps" : "vs", (unsigned long long)key.hash,
                (unsigned long long)key.modification, whose);
  std::ofstream(folder / name, std::ios::binary)
      .write(reinterpret_cast<const char*>(module.data()), std::streamsize(module.size() * 4));
}

// The module without the names of the tests that a draw may do without (../matched.h, TestMark), which only the game's
// form has.
Words without_marks(const Words& module, unsigned& marks) {
  spirv::Writer out;
  out.words.assign(module.begin(), module.begin() + spirv::kHeaderWords);
  spirv::ForEach(module.data(), module.size(), [&](const spirv::Instruction& i) {
    const bool mark = i.op() == spirv::OpName && (i.string(1)[0] == '?' || i.string(1)[0] == '!');
    marks += mark && i.string(1)[0] == '?';
    if (!mark) out.copy(i);
  });
  return out.words;
}

// Whether `ours` is `sdk` but for the places of the eight system constants that lie elsewhere in our format.
bool places_alone(const Words& ours, const Words& sdk) {
  if (ours.size() != sdk.size()) return false;
  size_t moved = 0, other = 0;
  spirv::ForEach(sdk.data(), sdk.size(), [&](const spirv::Instruction& i) {
    const bool place = i.op() == spirv::OpMemberDecorate && i.operand(2) == spirv::kOffset;
    for (size_t w = 0; w < i.count; ++w) {
      if (ours[i.at + w] != sdk[i.at + w]) ++(place && w == 4 ? moved : other);
    }
  });
  return moved == 8 && !other && std::equal(ours.begin(), ours.begin() + spirv::kHeaderWords, sdk.begin());
}

// Which instruction of a module holds a word, and its opcode.
std::string where(const Words& module, size_t word) {
  std::string text = "in the header";
  size_t n = 0;
  spirv::ForEach(module.data(), module.size(), [&](const spirv::Instruction& i) {
    if (i.at <= word) text = "instruction " + std::to_string(n) + " (op " + std::to_string(i.op()) + ")";
    ++n;
  });
  return text;
}

}  // namespace

int main(int argc, char** argv) {
  std::vector<std::filesystem::path> inputs;
  std::filesystem::path out, ours_path;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--out") && i + 1 < argc) {
      out = argv[++i];
    } else if (!std::strcmp(argv[i], "--ours") && i + 1 < argc) {
      ours_path = argv[++i];
    } else {
      inputs.push_back(argv[i]);
    }
  }
  if (inputs.size() < 2) {
    std::puts("usage: compare_translator <prepared set> <storage or folder>... [--out <folder>] [--ours <prepared set>]");
    return 2;
  }
  std::string error;
  PreparedSet set;
  if (!set.Read(inputs[0], &error)) return std::printf("%s\n", error.c_str()), 2;
  TranslatorConfig config;
  if (!ParseConfig(set.config_text(), config, &error) || !translate::Translator::Supports(config, &error)) {
    return std::printf("%s\n", error.c_str()), 2;
  }

  std::vector<std::filesystem::path> storages;
  for (size_t i = 1; i < inputs.size(); ++i) {
    if (!std::filesystem::is_directory(inputs[i])) {
      storages.push_back(inputs[i]);
      continue;
    }
    for (const auto& entry : std::filesystem::recursive_directory_iterator(inputs[i])) {
      if (entry.path().extension() == ".pipelines") storages.push_back(entry.path());
    }
  }
  std::map<std::pair<uint8_t, uint64_t>, Words> microcode;
  for (const auto& path : storages) {
    StorageContents contents;
    if (!ReadStorage(path, contents, &error)) return std::printf("%s\n", error.c_str()), 2;
    for (StoredShader& s : contents.shaders) microcode.emplace(std::make_pair(s.type, s.hash), std::move(s.ucode));
  }

  // The analysis of every shader.
  std::map<std::pair<uint8_t, uint64_t>, translate::Program> programs;
  unsigned analysed = 0, wrong_analysis = 0;
  for (auto& [key, words] : microcode) {
    for (uint32_t& w : words) w = w >> 24 | (w >> 8 & 0xFF00) | (w << 8 & 0xFF0000) | w << 24;
    translate::Program program;
    if (!translate::Analyze(ShaderType(key.first), words.data(), words.size(), program, &error)) {
      std::printf("shader %016llX: %s\n", (unsigned long long)key.second, error.c_str());
      ++wrong_analysis;
      continue;
    }
    if (const ShaderAnalysis* theirs = set.FindAnalysis({key.first, key.second})) {
      ++analysed;
      if (!(*theirs == program.analysis)) {
        ++wrong_analysis;
        std::printf("shader %016llX: another analysis\n", (unsigned long long)key.second);
      }
    }
    programs.emplace(key, std::move(program));
  }

  // The translations, the same order every time.
  std::vector<const std::pair<const TranslationKey, std::vector<uint8_t>>*> records;
  for (const auto& record : set.records()) records.push_back(&record);
  std::sort(records.begin(), records.end(), [](const auto* a, const auto* b) {
    return std::tie(a->first.type, a->first.hash, a->first.modification) <
           std::tie(b->first.type, b->first.hash, b->first.modification);
  });
  if (!out.empty()) std::filesystem::create_directories(out);
  const translate::Translator translator(config);
  TranslatorConfig game_config = config;
  game_config.format = kConfigFormat;
  game_config.zero_products = ZeroProducts::kMarked;
  const translate::Translator game(game_config);
  PreparedSet game_set;
  game_set.SetConfig(ConfigText(game_config), ConfigHash(ConfigText(game_config)));
  for (const auto& [key, analysis] : set.analyses()) game_set.AddAnalysis(key, analysis);
  unsigned game_good = 0, game_wrong = 0, marks = 0;
  unsigned equal[2] = {}, differ[2] = {}, refused = 0, no_microcode = 0, shown = 0;
  size_t words_made = 0;
  std::chrono::steady_clock::duration time{};
  for (const auto* record : records) {
    const TranslationKey& key = record->first;
    const auto program = programs.find({key.type, key.hash});
    if (program == programs.end()) {
      ++no_microcode;
      continue;
    }
    Words ours, theirs(record->second.size() / 4);
    std::memcpy(theirs.data(), record->second.data(), theirs.size() * 4);
    const bool quad = key.type == uint8_t(ShaderType::kPixel) && bf::render::draw::quad_predication(key.hash);
    const auto start = std::chrono::steady_clock::now();
    const bool made = translator.translate(program->second, key.modification, quad, ours, &error);
    time += std::chrono::steady_clock::now() - start;
    if (!made) {
      ++refused;
      std::printf("shader %016llX modification %016llX: %s\n", (unsigned long long)key.hash,
                  (unsigned long long)key.modification, error.c_str());
      continue;
    }
    words_made += ours.size();
    Words for_game;
    const bool good = game.translate(program->second, key.modification, quad, for_game, &error) &&
                      places_alone(without_marks(for_game, marks), ours);
    ++(good ? game_good : game_wrong);
    if (!good && game_wrong < 6) {
      std::printf("shader %016llX modification %016llX: in our format more than the eight places differs\n",
                  (unsigned long long)key.hash, (unsigned long long)key.modification);
    }
    std::vector<uint8_t> bytes(for_game.size() * 4);
    std::memcpy(bytes.data(), for_game.data(), bytes.size());
    game_set.Add(key, std::move(bytes));
    if (ours == theirs) {
      ++equal[key.type];
      continue;
    }
    ++differ[key.type];
    if (shown++ < 12) {
      size_t at = spirv::kHeaderWords;  // the bound of the ids differs with any instruction
      while (at < ours.size() && at < theirs.size() && ours[at] == theirs[at]) ++at;
      std::printf("%s shader %016llX modification %016llX differs at word %zu, ours %s, theirs %s (%zu words, theirs "
                  "%zu; %u ids, theirs %u)\n",
                  key.type ? "pixel" : "vertex", (unsigned long long)key.hash, (unsigned long long)key.modification, at,
                  where(ours, at).c_str(), where(theirs, at).c_str(), ours.size(), theirs.size(),
                  ours[spirv::kBoundWord], theirs[spirv::kBoundWord]);
    }
    if (!out.empty()) {
      write(out, key, "ours", ours);
      write(out, key, "theirs", theirs);
    }
  }
  const double seconds = std::chrono::duration<double>(time).count();
  std::printf("analysis: %u shaders compared, %u wrong\n", analysed, wrong_analysis);
  std::printf("vertex: %u equal, %u differ; pixel: %u equal, %u differ; %u refused, %u without microcode\n", equal[0],
              differ[0], equal[1], differ[1], refused, no_microcode);
  std::printf("%zu words made in %.3f s on one thread\n", words_made, seconds);
  std::printf("in the game's own format: %u differ in the eight places alone, %u in more; %u of the tests for a factor "
              "of 0 have a name\n", game_good, game_wrong, marks);
  if (!ours_path.empty() && !game_set.Write(ours_path, &error)) return std::printf("%s\n", error.c_str()), 1;
  return equal[0] + equal[1] && !differ[0] && !differ[1] && !refused && !wrong_analysis && !no_microcode && !game_wrong
             ? 0
             : 1;
}
