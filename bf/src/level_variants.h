// Level variants: levels made from the player's own game files when first loaded (level_variants.cpp).
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace bf1943 {

struct LevelVariant {
  const char* folder;       // its folder under dist\xenon\levels, lower case
  const char* base_folder;  // the level whose terrain, pictures and voice overs it uses: "wake_island_s"
  const char* level;        // the name a server loads
  const char* title;        // as players read it
  // Writes the variant's reduced-level-00.fbrb to `out` from the game's files in `game` (false: it could not).
  bool (*build)(const std::filesystem::path& game, const std::filesystem::path& out);
  bool when_loaded = false;  // ours: made when a match first loads it, not at the program's start
};
const std::vector<LevelVariant>& LevelVariants();

// Where the game's files are and the user's folder (its cache holds the variants' archives).
void SetLevelVariantRoots(const std::filesystem::path& game, const std::filesystem::path& user);
// The level now loaded is a variant (its own archive was the last level archive the game opened).
bool LevelVariantLoaded();
// Ours: the variant's own archive in the cache; empty: the folder is no built in variant's.
std::filesystem::path VariantArchive(const std::string& folder);

// The folder whose files in dist\xenon\levels stand for a level folder's: a built-in variant's base level
// ("wake_island_frozen" -> "wake_island_s"), else the folder itself.
std::string LevelFilesFolder(const std::string& folder);
// The folder of the level archive the game opened last ("wake_island_s", "wake_island_frozen"; level_variants.cpp).
std::string LastLevelFolder();

// A file open's object attributes (guest address): a variant's path swapped for the file it stands for, until
// RestoreLevelOpen (called after the kernel's own open).
struct LevelOpenRedirect {
  uint32_t attributes = 0, old_name = 0, block = 0;
};
bool RedirectLevelOpen(uint8_t* base, uint32_t attributes, LevelOpenRedirect& r);
void RestoreLevelOpen(uint8_t* base, const LevelOpenRedirect& r);

}  // namespace bf1943
