#pragma once
// The player's folder (bf1943_app.cpp's PlayerUserDir): "user" beside the exe, or on Linux RecompLauncher's data folder
// when it starts the game (RECOMPLAUNCHER_DATA, <install>/recompdata). Only the choice: nothing is read, made, copied
// or moved here, so a folder an earlier start kept in usr/bin/user is left as it is (bf/tests/user_dir_tests.cpp).

#include <filesystem>

namespace bf1943 {

// player_root: the exe's folder (PlayerRoot). launcher_data: RECOMPLAUNCHER_DATA, or null when it isn't set.
inline std::filesystem::path UserDirFor(const std::filesystem::path& player_root, const char* launcher_data) {
#if defined(__linux__)
  if (launcher_data && *launcher_data) return launcher_data;
#else
  (void)launcher_data;
#endif
  return player_root / "user";
}

}  // namespace bf1943
