// The player's own folder: "user" beside the program, as Reborn has it, or a folder of the player's account where nothing
// can be written beside the program.
//
// That is so in Program Files, in a folder that Windows protects against programs it does not know (the desktop and the
// documents, with "controlled folder access"), on a disk that is read only, and for files that belong to an administrator
// because the program ran as one once. The game then ran, and at its end the settings, the player's name, the key of
// their career, the achievements and the shaders were gone, without a word.
//
// Reborn's start asks here by patches/0053-protected-folder.patch.
#pragma once

#include <filesystem>

namespace bf::reborn
{

// `beside` when a file can be written there, else the account's folder. What the player has in the other one is taken along
// when it is newer, without the caches and the logs. What it takes the place of goes into a folder "before <date and time>"
// there, and nothing is ever deleted (docs/r2d/pc.md, "A player with files in both places"). The log says where they play
// from.
std::filesystem::path player_folder(const std::filesystem::path &beside);

// The same with the account's folder given (empty: there is none).
std::filesystem::path player_folder(const std::filesystem::path &beside, const std::filesystem::path &account);

} // namespace bf::reborn
