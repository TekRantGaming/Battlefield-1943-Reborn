// The two sides on the Isle of Arran (docs/r2d/sides.md): the British in the place of the United States, the Germans in the place of
// Japan, on that map alone. What a soldier is, his guns, the fighters and the screen stand in files that the game opens anew for every
// map. For the Isle of Arran it gets other ones: made once on the player's PC, out of the player's own, with what is ours put in.
//
// To the game they are still its two sides. Teams, rules, damage, movements, physics and the network are as on every other map.
#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace bf1943::lvl
{
struct OutEntry;
}

namespace bf::reborn::sides
{

// A file of the game that the island has in its own version. `file`: below the folder of the game's levels. `folder`: where ours lies
// beside the levels that Reborn makes, as they do under the name reduced-level-00.fbrb.
struct Own
{
    const char *file, *folder;
};
// Which one the game asks for: the path in small letters. Nullptr: none of them.
const Own *own_of(std::string_view path);
bool is_folder(std::string_view folder);

// It is there and whole afterwards, or this says why not in the log and the game's own file serves. `levels`: of the game.
bool have(const Own &own, const std::filesystem::path &levels, const std::filesystem::path &made);

// The island's level itself: tanks, cars, boats and carriers. And what decides how they come out, for the level's recipe.
void level(std::vector<bf1943::lvl::OutEntry> &entries);
std::string word();

} // namespace bf::reborn::sides
