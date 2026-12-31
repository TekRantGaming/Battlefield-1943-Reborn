// See files.h.
#include "files.h"

#include <fstream>
#include <iterator>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace bf::render::event {

std::filesystem::path event_folder() {
#ifdef _WIN32
  wchar_t path[32768] = {};
  const DWORD length = GetModuleFileNameW(nullptr, path, DWORD(std::size(path)));
  const std::filesystem::path program(std::wstring(path, length));
#else
  std::error_code none;
  const std::filesystem::path program = std::filesystem::read_symlink("/proc/self/exe", none);
#endif
  return program.parent_path() / "data" / "christmas";
}

std::vector<uint8_t> read_file(const std::filesystem::path& path) {
  std::error_code none;
  if (!std::filesystem::is_regular_file(path, none)) return {};
  const uintmax_t size = std::filesystem::file_size(path, none);
  std::vector<uint8_t> bytes(none ? 0 : size_t(size));
  std::ifstream file(path, std::ios::binary);
  if (!file.read(reinterpret_cast<char*>(bytes.data()), std::streamsize(bytes.size()))) bytes.clear();
  return bytes;
}

std::string path_text(const std::filesystem::path& path) {
  const std::u8string text = path.u8string();
  return std::string(text.begin(), text.end());
}

}  // namespace bf::render::event
