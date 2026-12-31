// The modules that a test puts into a folder for spirv-val, one file each: 14,000 of them in three tests, 1.5 GB. run.py has
// moved the files of the run before to "<folder>.before". A file there that holds the same words is moved back, and only a
// module that is new or different is written. So the folder holds what this run made, each word of it, and nothing else.
#pragma once

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

namespace bf_shaders::test {

inline uint32_t g_modules_as_before = 0, g_modules_written = 0;

inline bool holds(const std::filesystem::path& path, const std::vector<uint32_t>& module) {
  std::error_code error;
  if (std::filesystem::file_size(path, error) != module.size() * 4 || error) return false;
  std::vector<uint32_t> words(module.size());
  std::ifstream file(path, std::ios::binary);
  return file.read(reinterpret_cast<char*>(words.data()), std::streamsize(words.size() * 4)) && words == module;
}

inline void put_module(const std::filesystem::path& folder, const std::string& name, const std::vector<uint32_t>& module) {
  std::filesystem::path before = folder;
  before += ".before";
  before /= name;
  if (holds(before, module)) {
    std::error_code error;
    std::filesystem::rename(before, folder / name, error);
    if (!error) {
      ++g_modules_as_before;
      return;
    }
  }
  std::ofstream(folder / name, std::ios::binary)
      .write(reinterpret_cast<const char*>(module.data()), std::streamsize(module.size() * 4));
  ++g_modules_written;
}

inline void say_modules() {
  std::printf("modules for spirv-val: %u written, %u the same as in the run before\n", g_modules_written, g_modules_as_before);
}

}  // namespace bf_shaders::test
