// Our setup tool: translates every listed shader with our own translator (../translate) and writes the prepared set.
//
//   bf_make_set --config <configuration text> --out <prepared set> [--threads <n>]
//               <storage file or folder> ...
//
// The inputs and the set are those of the older tool with the SDK's translator (shader_setup.cpp), and the two sets are
// equal byte for byte (test/run.py). Nothing of ReXGlue is compiled or linked. The game needs no set file, since it
// makes its shaders itself (../shader_maker.h). This tool is for tests that want a file, and for looking at shaders.
//
// Built by reference.py setup --tool ours, or by hand: every .cpp of ../translate, ../prepared_set.cpp,
// ../storage_reader.cpp, ../shader_list.cpp, ../shader_maker.cpp and this file, C++20, with the folder of xxhash.h.
#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

#include "../shader_maker.h"
#include "setup_tool.h"

int main(int argc, char** argv) {
  using namespace bf_shaders;
  setup::Job job;
  if (const int code = setup::Start(argc, argv, "bf_make_set", job)) return code;
  ShaderMaker maker;
  std::string error;
  if (!maker.Create(job.config, &error)) {
    std::fprintf(stderr, "%s\n", error.c_str());
    return 1;
  }
  PreparedSet set;
  set.SetConfig(maker.config_text(), maker.config_hash());
  std::vector<std::string> errors;
  const auto start = std::chrono::steady_clock::now();
  const size_t failed = MakeAll(maker, job.list, job.threads, set, errors);
  const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  for (const std::string& e : errors) std::fprintf(stderr, "%s\n", e.c_str());
  return setup::Finish(job, set, maker.stats().refused_shaders, failed, seconds);
}
