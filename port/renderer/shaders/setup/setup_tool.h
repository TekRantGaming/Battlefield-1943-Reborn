// What the two setup tools share: their arguments, the configuration, the check of the file written and the report.
// make_set.cpp translates with our own translator, shader_setup.cpp with the SDK's.
#pragma once

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "../prepared_set.h"
#include "../shader_list.h"
#include "../translator_config.h"

namespace bf_shaders::setup {

struct Job {
  std::filesystem::path config_path, out_path;
  std::vector<std::filesystem::path> inputs;
  unsigned threads = 0;  // 0: as many as the machine has (make_set only)
  std::string config_text;
  TranslatorConfig config;
  ShaderList list;
};

// The arguments, the configuration and the inputs. 0 when the job can go on, else the tool's exit code.
inline int Start(int argc, char** argv, const char* name, Job& job) {
  bool good = true;
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--config" && i + 1 < argc) {
      job.config_path = argv[++i];
    } else if (arg == "--out" && i + 1 < argc) {
      job.out_path = argv[++i];
    } else if (arg == "--threads" && i + 1 < argc) {
      job.threads = unsigned(std::strtoul(argv[++i], nullptr, 10));
    } else if (arg.rfind("--", 0) == 0) {
      good = false;
    } else {
      job.inputs.emplace_back(arg);
    }
  }
  if (!good || job.config_path.empty() || job.out_path.empty() || job.inputs.empty()) {
    std::fprintf(stderr, "usage: %s --config <file> --out <prepared set> [--threads <n>] <storage file or "
                         "folder> ...\n", name);
    return 2;
  }
  std::string error;
  std::ifstream file(job.config_path, std::ios::binary);
  if (!file) error = "cannot be read";
  job.config_text.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
  if (error.empty() && ParseConfig(job.config_text, job.config, &error) && ConfigText(job.config) != job.config_text) {
    error = "not in the form the game writes";
  }
  if (!error.empty()) {
    std::fprintf(stderr, "configuration %s: %s\n", job.config_path.string().c_str(), error.c_str());
    return 1;
  }
  std::vector<std::string> errors;
  AddInputs(job.inputs, job.list, errors);
  for (const std::string& e : errors) std::fprintf(stderr, "skipped: %s\n", e.c_str());
  AddForms(job.config, job.list);
  return 0;
}

// Writes the set, reads the file back, compares it with what was made and prints the report. `shaders_failed` are the
// shaders with no analysis, `failed` the translations that could not be made. The tool's exit code.
inline int Finish(const Job& job, const PreparedSet& set, uint64_t shaders_failed, uint64_t failed, double seconds) {
  std::string error;
  if (!set.Write(job.out_path, &error)) {
    std::fprintf(stderr, "%s\n", error.c_str());
    return 1;
  }
  PreparedSet back;
  if (!back.Read(job.out_path, &error)) {
    std::fprintf(stderr, "read back: %s\n", error.c_str());
    return 1;
  }
  uint64_t differ = back.size() != set.size() || back.analysis_count() != set.analysis_count() ||
                    back.config_text() != set.config_text();
  uint64_t bytes = 0;
  for (const auto& [key, spirv] : set.records()) {
    const std::vector<uint8_t>* found = back.Find(key);
    differ += !found || *found != spirv;
    bytes += spirv.size();
  }
  for (const auto& [key, analysis] : set.analyses()) {
    const ShaderAnalysis* found = back.FindAnalysis(key);
    differ += !found || !(*found == analysis);
  }
  if (differ) {
    std::fprintf(stderr, "read back: %llu records differ from what was made\n", (unsigned long long)differ);
    return 1;
  }
  uint64_t no_microcode = 0;
  for (const auto& t : job.list.translations) no_microcode += !job.list.has_microcode(t);
  const auto count = [](const char* what, uint64_t n) { std::printf("%s\t%llu\n", what, (unsigned long long)n); };
  count("files read", job.list.files);
  count("files unreadable", job.list.unreadable);
  count("files passed over for their name", job.list.unnamed);
  count("storage files cut short", job.list.cut_short);
  count("shaders with microcode", job.list.microcode.size());
  count("storage files with a wrong record", job.list.damaged);
  count("configuration format", job.config.format);
  count("translations listed", job.list.translations.size());
  count("translations with the nan_clip bit added", job.list.nan_clip_added);
  count("translations with the nan_clip bit taken off", job.list.nan_clip_dropped);
  count("translations with other pixel position bits added", job.list.param_gen_added);
  count("translations without microcode", no_microcode);
  count("translations failed", failed);
  count("prepared", set.size());
  count("prepared vertex", set.count(ShaderType::kVertex));
  count("prepared pixel", set.count(ShaderType::kPixel));
  count("spirv bytes", bytes);
  count("shaders whose analysis failed", shaders_failed);
  count("analysis records", set.analysis_count());
  std::printf("read back equal\t%zu translations, %zu analysis records\n", back.size(), back.analysis_count());
  std::printf("seconds\t%.3f\n", seconds);
  std::printf("configuration hash\t%016llX\n", (unsigned long long)set.config_hash());
  return 0;
}

}  // namespace bf_shaders::setup
