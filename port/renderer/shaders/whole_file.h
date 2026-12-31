// Files read whole, replaced in one step and added to, for the caches of this folder. Standard C++20.
//
// Another program may hold a file for a moment: an antivirus that looks at a new one, a cloud folder, a search index, a
// backup. Windows refuses to open or to replace it meanwhile. That is waited for, on the threads that read and write the
// caches: without it the results of a session were lost, or a whole list was taken for a file of no known kind.
#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <memory>
#include <span>
#include <system_error>
#include <thread>
#include <vector>

namespace bf_shaders {

inline constexpr std::chrono::milliseconds kFilePatience{2000}, kFileAskAgain{25};

// `done` again and again until it is true or the time is over.
template <typename Done>
bool WithPatience(const Done& done) {
  const auto until = std::chrono::steady_clock::now() + kFilePatience;
  while (!done()) {
    if (std::chrono::steady_clock::now() >= until) return false;
    std::this_thread::sleep_for(kFileAskAgain);
  }
  return true;
}

// Opens the file at its end. False when it is missing or cannot be read.
inline bool OpenFile(const std::filesystem::path& path, std::ifstream& file) {
  std::error_code error;
  bool there = true;
  WithPatience([&] {
    file.clear();
    file.open(path, std::ios::binary | std::ios::ate);
    there = file.is_open() || std::filesystem::is_regular_file(path, error);
    return file.is_open() || !there;
  });
  return file.is_open();
}

// The file's bytes in one read. False when it is missing or cannot be read. Not by a stream: Microsoft's asks Windows for
// 4 KB at a time however much it is asked for, and the results of another maker's driver are up to 330 MB.
inline bool ReadFile(const std::filesystem::path& path, std::vector<uint8_t>& data) {
  data.clear();
  struct Close {
    void operator()(std::FILE* file) const { std::fclose(file); }
  };
  std::unique_ptr<std::FILE, Close> file;
  std::error_code error;
  WithPatience([&] {
#ifdef _WIN32
    file.reset(_wfopen(path.c_str(), L"rb"));
#else
    file.reset(std::fopen(path.c_str(), "rb"));
#endif
    return file || !std::filesystem::is_regular_file(path, error);
  });
  const uintmax_t size = file ? std::filesystem::file_size(path, error) : 0;
  if (!file || error) return false;
  data.resize(size_t(size));
  std::setvbuf(file.get(), nullptr, _IONBF, 0);
  data.resize(std::fread(data.data(), 1, data.size(), file.get()));
  return data.size() == size;
}

// Writes the parts, one after another, beside the file's place and puts them there once they are whole. So a program
// that is ended meanwhile leaves the old file or the new one, never a piece. False when the disk did not take it: the
// old file stays.
inline bool ReplaceFile(const std::filesystem::path& path, std::initializer_list<std::span<const uint8_t>> parts) {
  std::error_code error;
  std::filesystem::create_directories(path.parent_path(), error);
  std::filesystem::path part = path;
  part += ".part";
  bool good;
  {
    std::ofstream file(part, std::ios::binary | std::ios::trunc);
    for (const std::span<const uint8_t>& bytes : parts) {
      file.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    }
    file.close();
    good = bool(file);
  }
  // A folder in its place stays one, however long one waits.
  if (good && !std::filesystem::is_directory(path, error)) {
    good = WithPatience([&] {
      std::filesystem::rename(part, path, error);
      return !error;
    });
    if (good) return true;
  }
  std::filesystem::remove(part, error);
  return false;
}

// Adds the bytes to the end of the file. False when the disk did not take all of them.
inline bool AppendFile(const std::filesystem::path& path, std::span<const uint8_t> bytes) {
  std::ofstream file;
  WithPatience([&] {
    file.clear();
    file.open(path, std::ios::binary | std::ios::app);
    return file.is_open();
  });
  if (!file.is_open()) return false;
  file.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
  return bool(file.flush());
}

}  // namespace bf_shaders
