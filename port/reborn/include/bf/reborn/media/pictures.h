// Pictures for the EXTRAS pages, read beside the menu's thread: from a file, or from the web through a folder of the player's own
// cache (docs/r2d/extras.md). And what the gallery and the music need out of the player's game files.
#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace bf::reborn::media
{

struct LoadedPicture
{
    std::atomic<bool> done{false};
    std::vector<std::uint8_t> rgba; // empty when no source had it
    int width = 0, height = 0;
};

struct PictureOrder
{
    std::vector<std::string> sources; // one after another until one answers: https://..., or the path of a file (UTF-8)
    std::filesystem::path cache;      // where those from the web are kept
    int widest = 0;                   // made smaller to this, 0: as it is
    bool grow = false;                // a small picture of the game four times as large, softly, for a large view
    bool trim = false;                // without the clear edge around it
};
// One thread reads them, in the order in which they were asked for. Nothing runs when nothing is asked for.
std::shared_ptr<LoadedPicture> load_picture(PictureOrder order);
// Those that still wait are not read any more (the page was left).
void forget_pictures();

// The oldest files go until the folder holds no more than `most` bytes. `keep` stays.
void keep_small(const std::filesystem::path &folder, std::uintmax_t most, const std::filesystem::path &keep = {});

// By area where it gets smaller, by the curve through the points (Catmull and Rom) where it gets larger. For the tests as well.
void smaller(std::vector<std::uint8_t> &rgba, int &width, int &height, int to_width);
void larger(std::vector<std::uint8_t> &rgba, int &width, int &height, int times);

// Out of the player's own game files, once, into their cache: the pictures that the menus did not need before.
struct GamePicture
{
    const char *archive, *entry, *file;
};
void make_game_pictures(const std::filesystem::path &game, const std::filesystem::path &folder, std::vector<GamePicture> pictures);

// A piece of music out of the game's files as a WAV file, on a thread of its own.
struct GameMusic
{
    const char *head_archive, *head, *data_archive, *data; // no data archive: the head has it all
};
enum class Made
{
    kWorking,
    kThere,
    kNot,
};
std::shared_ptr<std::atomic<Made>> make_music(const std::filesystem::path &game, const std::filesystem::path &file, const GameMusic &music);

} // namespace bf::reborn::media
