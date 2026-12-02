// The player's folder (bf/src/user_dir.h): RecompLauncher's data folder on Linux when RECOMPLAUNCHER_DATA is set,
// "user" beside the exe otherwise. A folder an earlier start kept in usr/bin/user is left exactly as it was, and
// nothing is copied into the data folder; without the launcher the choice is the one from before it. A fake install in
// a scratch folder.
//
// Build (no game, no SDK): clang++ -std=c++20 -I bf/src bf/tests/user_dir_tests.cpp -o user_dir_tests
// Usage: user_dir_tests <scratch folder>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>

#include "user_dir.h"

namespace fs = std::filesystem;
using bf1943::UserDirFor;

static int failures = 0;
#define CHECK(x)                                                    \
  do {                                                              \
    if (!(x)) {                                                     \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x);      \
      ++failures;                                                   \
    }                                                               \
  } while (0)

static void Write(const fs::path& p, const std::string& text) {
  fs::create_directories(p.parent_path());
  std::ofstream(p, std::ios::binary) << text;
}

// Every entry under dir (relative path -> contents, "<dir>" for a folder).
static std::map<std::string, std::string> Snapshot(const fs::path& dir) {
  std::map<std::string, std::string> out;
  if (!fs::exists(dir)) return out;
  for (const auto& e : fs::recursive_directory_iterator(dir)) {
    const std::string rel = fs::relative(e.path(), dir).generic_string();
    if (e.is_directory()) {
      out[rel] = "<dir>";
    } else {
      std::ostringstream s;
      s << std::ifstream(e.path(), std::ios::binary).rdbuf();
      out[rel] = s.str();
    }
  }
  return out;
}

int main(int argc, char** argv) {
  if (argc < 2) {
    std::printf("usage: user_dir_tests <scratch folder>\n");
    return 2;
  }
  const fs::path install = fs::path(argv[1]) / "user_dir_tests";
  fs::remove_all(install);
  const fs::path exe_dir = install / "usr" / "bin";  // the unpacked AppImage's program folder
  const fs::path old_user = exe_dir / "user";
  const fs::path data = install / "recompdata";
  Write(old_user / "bf1943-settings.txt", "name=Old\n");
  Write(old_user / "achievements" / "5841097E.toml", "[unlocked]\n");
  Write(old_user / "bf1943.log", "an earlier start\n");
  fs::create_directories(data);  // the launcher makes it before the game starts
  const auto old_before = Snapshot(old_user);

  // Under the launcher: its data folder on Linux, "user" beside the exe elsewhere (Windows plays from there).
  const fs::path under = UserDirFor(exe_dir, data.string().c_str());
#if defined(__linux__)
  CHECK(under == data);
#else
  CHECK(under == old_user);
#endif

  // Without the launcher (unset or empty): "user" beside the exe, as before.
  CHECK(UserDirFor(exe_dir, nullptr) == old_user);
  CHECK(UserDirFor(exe_dir, "") == old_user);
  CHECK(UserDirFor(install, nullptr) == install / "user");  // the Windows download: <root>\bf1943.exe, <root>\user

  // The old folder is left alone, and nothing is copied into the data folder (no marker, no .copying items).
  CHECK(Snapshot(old_user) == old_before);
  CHECK(Snapshot(data).empty());
  CHECK(!fs::exists(data / ".copied-from-program-folder"));

  fs::remove_all(install);
  if (failures) {
    std::printf("%d failure(s)\n", failures);
    return 1;
  }
  std::printf("user_dir_tests: all passed\n");
  return 0;
}
