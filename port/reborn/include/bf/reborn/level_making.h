// The levels that Reborn makes itself, out of the game's own files, on the PC that plays them: Rush, Air Superiority on the
// islands, Large Conquest, the ice map. How one is made once and no more, and what happens when it cannot be made.
//
// The game's loader believes what it is given. A level that is missing, or that is another one than its name says, ends the
// program in the middle of the loading. So a level is always had before the game opens it, and nobody is left without a word:
// - a disk that is full, or a folder that nobody may write into, keeps nobody from playing. The level stays in memory then;
// - a game's file that is missing or damaged is found and named, and the same level is not tried again in that run;
// - several programs of one PC, the server of a match hosted here, the player's game, the second player's, make a level once
//   between them. Who comes later waits for it and takes the same file, by a second name for it;
// - what a program left behind that ended in the middle of it is taken away.
//
// The makers (game/rush_level.inc, air_levels.inc, large_conquest.inc, xmas_frozen.cpp) only make. All else is here. This file
// knows nothing of what is in a level, and needs no game.
#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace bf::reborn::level_making
{

// ---- why a level cannot be had ----

enum class Reason
{
    none,
    game_file, // one of the game's files is missing or damaged
    memory,    // the PC has not enough of it
    disk,      // the disk does not take it, and this thread keeps nothing in memory (Quiet). Never what trouble_of says
    other,     // the files are good, and something in them is not as the maker knows it
};
struct Trouble
{
    Reason reason = Reason::none;
    std::string file; // of the game, below its levels: "wake_island_s/terrain-00.fbrb"
    std::string said; // for the log
    explicit operator bool() const { return reason != Reason::none; }
};
// In plain English, for a server's log and its status. The menus say the same in the player's language.
std::string words(const Trouble &trouble);
// For another program, which says it in its own player's language.
std::string packed(const Trouble &trouble);
Trouble unpacked(const std::string &text);

// ---- one level ----

struct Level
{
    std::filesystem::path archive;   // <cache>/levels/<folder>/reduced-level-00.fbrb
    std::filesystem::path game;      // the folder of the game's levels
    std::string recipe;              // what it is made by, one line: with another one it is another level
    std::vector<std::string> from;   // the game's files that it is made of, below `game`
    bool ground = false;             // it has a ground of its own beside it, terrain-00.fbrb
    std::filesystem::path picture;   // for the pause menu's map. Empty: none of its own
    std::function<bool()> make;      // all of it. False, or an exception that says why
    std::function<bool()> draw = {}; // the picture alone, out of the finished level
};

// The level is there and whole afterwards: as an earlier run left it, or taken from another folder, or made now. False: it
// cannot be had, see trouble_of. Any thread; two that ask for the same one get the same.
bool have(const Level &level);
Trouble trouble_of(const std::filesystem::path &archive);
// Whether have() was good for it in this run and its files are still there.
bool ready(const std::filesystem::path &archive);
// A short sum of what decides the level: how it is made, and what the game's files say about things and heights. It is the
// same on every system, and pictures are not in it. 0: not known.
std::uint32_t sum_of(const std::filesystem::path &archive);

// From the reader of the archives, for that sum: the entries of an archive that was just read.
class Reads
{
  public:
    explicit Reads(const std::filesystem::path &archive);
    ~Reads();
    Reads(const Reads &) = delete;
    Reads &operator=(const Reads &) = delete;
    explicit operator bool() const { return bool(level_); } // a level is made on this thread
    void entry(std::string_view name, const std::uint8_t *data, std::size_t size);

  private:
    std::shared_ptr<struct Active> level_;
    std::string file_;
    std::uint64_t sum_ = 0;
};

// ---- while it is made ----

enum class Part
{
    reading, // the game's files
    bases,   // what stands in the level
    drawing, // its pictures
    packing,
};
inline constexpr int kParts = 4;

struct Making
{
    std::string folder; // of the level. Empty: none is made
    Part part = Part::reading;
    bool elsewhere = false; // another program makes it, and this one waits
    bool awaited = false;   // somebody waits for it here: a join, a load. Else it is made ahead
};
Making now();
void part(Part part); // from the makers: this comes now

// What a thread that helps the maker has to know: whose level it is, that others come first, where its archives go.
struct Pace
{
    std::shared_ptr<struct Active> level;
    bool quiet = false, memory = false, disk_only = false;
};
Pace pace();
void keep_pace(const Pace &pace); // the helper, at its beginning

// While it lives nobody waits for what this thread makes: it stays behind the others, and other programs' quiet makers come
// one after the other. Only for a thread that does nothing else, for on Linux it stays behind for good. When somebody asks for
// the same level meanwhile, it is hurried on. `disk_only`: it may be long until somebody plays the level, so memory keeps none
// that the disk does not take. have() is false for it then, and trouble_of has nothing: it is made when somebody asks for it.
class Quiet
{
  public:
    explicit Quiet(bool disk_only = false);
    ~Quiet();
    Quiet(const Quiet &) = delete;
    Quiet &operator=(const Quiet &) = delete;
};

// Somebody waits for this level now: whoever makes it ahead goes on faster.
void hurry(const std::filesystem::path &archive);

// ---- several programs ----

// The folder of levels that this program may take from and give to: the setting levels_from. Empty: none.
std::filesystem::path lender();
// A level in this folder of levels is made now by another program: how far it is.
std::optional<Part> made_elsewhere(const std::filesystem::path &levels, const std::string &folder);
Making others_make(const std::filesystem::path &levels); // any level there: which one

// ---- what the disk does not take ----

enum class Disk
{
    good,
    full,
    refuses, // nothing can be made in the folder
};
// What the last level found that was made here.
Disk disk();

// The bytes of an archive that is not on the disk. The program says once that it can give them to the game
// (level_variants.cpp); before that nothing is kept, and a writer that fails has failed.
using Kept = std::shared_ptr<const std::vector<std::uint8_t>>;
void can_serve();
bool serves();
bool memory_only(); // what this thread writes goes there and not to the disk
void keep(const std::filesystem::path &file, std::vector<std::uint8_t> bytes);
Kept kept(const std::filesystem::path &file);
void forget(const std::filesystem::path &file);
// While it lives this thread's archives stay in memory: a level that stands in for another one is never left on the disk.
class InMemory
{
  public:
    InMemory();
    ~InMemory();
    InMemory(const InMemory &) = delete;
    InMemory &operator=(const InMemory &) = delete;

  private:
    bool before_;
};

// ---- what lies on the disk ----

// At a program's start: files that a program left which ended in the middle, once nobody has written to them for ten minutes,
// and levels that no maker knows any more. `cache` is the user's; `known` answers for the name of a level's folder.
void clean(const std::filesystem::path &cache, const std::function<bool(const std::string &folder)> &known);
// What the levels in these caches take. A file with several names counts once.
std::uint64_t taken(const std::vector<std::filesystem::path> &caches);
// Takes them away, but for this folder's. What a program has open stays, or goes when it closes it.
void clear(const std::vector<std::filesystem::path> &caches, const std::string &but);

namespace testing
{
extern std::optional<std::uint64_t> room; // so many bytes are free
extern std::chrono::milliseconds patience; // for another program
void forget_all();                         // as in a new run
} // namespace testing

} // namespace bf::reborn::level_making
