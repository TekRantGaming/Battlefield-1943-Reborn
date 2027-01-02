// Level variants: levels made from the player's own game files when first loaded (level_variants.cpp).
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include <bf/reborn/level_making.h>  // ours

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

// Ours: the levels that this PC makes have to be there before the game opens them, for it ends on one that is not. The game's own
// four and the custom maps are none of these: they count as ready.
// Has it now, on this thread: made if it is not there. False: it cannot be played here, and LevelTrouble says why. `later`: nobody
// waits for it, so it stays behind the others, and what the disk does not take is left for the time when somebody does (false then,
// and no trouble).
bool HaveLevel(const std::string& folder, bool later = false);
bf::reborn::level_making::Trouble LevelTrouble(const std::string& folder);
// The same on a thread of its own, for a page that waits for it or for the next map. `ahead`: nobody waits yet; asked for once more
// without it, the same thread goes on faster. PreparedLevel says how it went: what was asked for last counts.
enum class LevelNow { kReady, kMaking, kFailed };
void PrepareLevel(const std::string& folder, bool ahead);
LevelNow PreparedLevel(const std::string& folder);
// Another level stands in for it in the load that is on or over: what the game shows is not what the server plays.
bool LevelStandsIn(const std::string& folder);
// What decides the level, as a short sum that a server and its players compare (level_making.h). 0: not known, or none of ours.
uint32_t LevelSum(const std::string& folder);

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
